# Silver Lantern: feature specification

Status snapshot: 2026-12-02. Target: Canon EOS 30D, Canon firmware 1.0.6, plus the Windows/Linux Digital Darkroom and the T3 Code Film Lab skill.

This is the product-level description of what each feature is intended to do, how it should work, and what evidence exists today. It complements [ROADMAP.md](ROADMAP.md), [PROJECT_STATE.md](PROJECT_STATE.md), [VERIFICATION.md](VERIFICATION.md) and [RISK_REGISTER.md](RISK_REGISTER.md); it does not replace them or authorize installation. The latest work is on separate branches, so pinned evidence links below deliberately refer to those revisions rather than implying all functionality is on master.

## 1. Product architecture and status

Silver Lantern consists of three cooperating products:

- **Camera:** a CF-hosted, RAM-resident extension to the EOS 30D, designed to coexist with Canon's normal photography functions.
- **Digital Darkroom:** non-destructive desktop RAW development, film rendering, multi-frame reconstruction, and SLN import/export.
- **Film Lab:** an agent-driven color-science toolkit that researches and creates reusable LUTs and film recipes.

Status terminology:

| Status | Meaning |
| --- | --- |
| Demonstrated on camera | Physical execution or feature evidence exists, scoped to the tested context. |
| Host-integrated | Available through the experimental desktop pipeline and tested on a computer. |
| Standalone | Implemented and tested independently; application-level integration is incomplete. |
| Offline platform | Source, firmware analysis or emulation evidence exists; no normal-operation camera validation. |
| Planned / blocked | Intended behavior, dependent on missing implementation, measurement or safety gates. |

Evidence labels retain the definitions in PROJECT_STATE: [SRC], [HOST], [EMU], [EXEC], [FEAT], [PHOTO], [RE], [DOC]. Host or emulator evidence is not physical-camera evidence.

### Pinned development baselines

- [Physical bootloader capture, 8707d93](https://github.com/NVCLOC/silver-lantern/commit/8707d934d0779613f8ab505becf027b0d45fa587)
- [Bootloader assessment and recovery review, cf7a033](https://github.com/NVCLOC/silver-lantern/blob/cf7a033/docs/DFLAGS_REVIEW_30D.md)
- [Normal-operation input and GUI, 728d0aa](https://github.com/NVCLOC/silver-lantern/commit/728d0aa78359c2354279f6e8c5df0af35bc4d385)
- [Desktop integration and color-space contract, e25c033](https://github.com/NVCLOC/silver-lantern/blob/e25c033/docs/DESKTOP_PIPELINE.md)
- [Desktop verification at e25c033](https://github.com/NVCLOC/silver-lantern/blob/e25c033/VERIFICATION.md)
- [Film Lab skill, 7a5cce6](https://github.com/NVCLOC/silver-lantern/blob/7a5cce6/.agents/skills/silver-lantern-film-lab/SKILL.md)

## 2. Camera platform and interface

| Feature | Intended user behavior and implementation | Status |
| --- | --- | --- |
| CF startup | Load the extension from a compatible CF card into RAM using the camera's native loading architecture. Keep the stock firmware responsible for photography. | Offline platform; native loader traced from the physical bootloader image, but normal-operation execution is unverified. |
| Stock fallback | With the SL card absent, the camera should boot into ordinary Canon operation. | Emulated fallback; not yet established for SL normal operation on this body. |
| JUMP shortcut | One press opens the SL interface from an appropriate idle shooting state; another closes it. Preserve Canon playback JUMP behavior and all stock shutter functions. | Host/emulated mapping and arbitration; press count and state detection need physical validation. |
| Six-tile menu | Emulsion, Fusion, Exposure, Low Light, Develop and System. Rear Quick Control Dial navigates, SET selects, MENU returns/exits as appropriate; use physical controls only. | Portable GUI and simulator; physical updater text/input demonstrated, full normal-context graphics not established. |
| Display ownership | The SL interface owns the LCD only when permitted. Canon can reclaim it for shooting, playback or shutdown; guest faults return ownership to Canon. | Host-integrated arbitration with emulated services; physical adapter pending. |
| Background development | A single low-priority development job yields to stock camera activity. No processing may hold resources needed by shooting, storage or power management. Pause, cancel or refuse work when safe interlocks are unavailable. | Planned camera integration; resource grants and scheduling must be measured. |
| Settings and recipes | Save user settings and recipes on removable media through versioned, recoverable configuration. Reopen the last valid configuration; malformed files fail safely. | Portable settings implementation; physical CF integration pending. |
| System diagnostics | Show firmware identity, capabilities, available development resources and actionable errors. Keep unsupported features disabled instead of pretending they work. | Partial updater diagnostics physically demonstrated; normal-context information pending. |
| Live View | If feasible within verified operating limits, show a genuine sensor preview on the LCD, with preview-only controls and clean return to normal operation. | Research only. Relevant ROM routines exist, but no verified full-field feed or stable photographic preview. Do not expose a working Live View control before proof. |

### Persistence and recovery policy

The owner accepts consideration of a single intentional persistent CF boot configuration change. Silver Lantern itself must remain RAM-resident. Replacement of the main firmware, alteration of the bootloader or MPU firmware, and changes to calibration or factory data are outside this scope. This product decision is not authorization to perform a write or a change to an existing release gate.

The latest recovery review found that Canon's update-mode entry itself rewrites a flash sector, even for a read-only SL payload (platform R-62). An interrupted rewrite may lack a verified recovery path. The runtime also differs from the stock processor startup environment (platform R-63). Both require resolution and evidence before physical normal-operation qualification. No guarantee of recovery from flash corruption is made.

## 3. Image-development foundation

| Feature | How it works | Status |
| --- | --- | --- |
| RAW input | Read Canon CR2 losslessly, parse EXIF and sensor metadata, reconstruct the sensor raster from lossless JPEG components and Canon slices. Never alter original files. | Desktop host-integrated; frozen camera path still needs the slice correction described below. |
| Sensor geometry | Interpret active-area metadata and CFA phase; crop to the valid sensor area with even-aligned boundaries. Keep a full-frame diagnostic option on the desktop. | Host-integrated. Latest 30D desktop crop is 3504 x 2334; nominal Canon output is 3504 x 2336. |
| Sensor calibration | Use measured black levels for matching ISO values and optional same-color neighbor replacement for provisional defective pixels. Generate profiles from authorized CR2 datasets; never modify camera calibration storage. | Host-integrated, limited calibration evidence. ISO 100/640/1600 measurements, provisional defect candidates; no measured white level or calibrated color matrix. |
| RAW development | Black subtraction, CFA demosaic, white balance, color conversion, linear-light processing and display encoding. | Host-integrated; actual camera resource/performance qualification pending. |
| Single-frame noise reduction | Chroma/luma reduction, banding and hot-pixel correction using available engine foundations; tune preservation of fine detail against real captures. | Portable foundations; photographic quality and camera integration remain open. |
| Bounded processing | Use rows, tiles, small reusable arenas and bounded scratch storage instead of requiring an entire decoded burst in RAM. Budget every stage and refuse jobs exceeding available resources. | Host implementations; no measured complete camera budget. |
| JPEG development | Develop a new JPEG with adjustable encoder quality; save as a separate output after successful processing. Never replace the CR2. | Host-integrated; camera storage/output unverified. |

**Known RAW correctness blocker:** the desktop integration fixed the two-component 30D CR2 slice-major/raster defect in `desktop/native/cr2_frame.c`; all four tested fixtures match dcraw sample for sample. The frozen engine and camera adapter remain affected. Camera photographic acceptance requires a reviewed correction and explicit re-freeze, not merely reuse of successful desktop results. See [desktop pipeline, CR2 reconstruction](https://github.com/NVCLOC/silver-lantern/blob/e25c033/docs/DESKTOP_PIPELINE.md#cr2-reconstruction-r-72).

## 4. Emulsion: digital film and custom looks

| Feature | How it works | Status |
| --- | --- | --- |
| Built-in film profiles | Select one of the 13 existing film-inspired recipes. The engine compiles tone response and applies white-balance bias, contrast, color response, saturation and push/pull. | Host-integrated; artistic approximations, not calibrated reproductions. |
| Editable recipes | Adjust exposure/push-pull, contrast, saturation, grain, halation and bloom non-destructively. Save a reusable recipe independently of the original RAW. | Host-integrated desktop; camera editor/storage pending. |
| Highlight and shadow response | Apply a soft shoulder, shadow toe and tonal separation to produce a film-inspired response. A look cannot recover sensor data that was clipped at capture. | Existing film renderer integrated; enhanced log-domain curve standalone. |
| Grain | Add deterministic, position-dependent texture. The advanced model supports stronger grain in shadows and highlight falloff; grain is separate from color grading. | Existing renderer integrated; advanced model standalone. |
| Halation | Add controlled colored glow around bright regions using spatial neighborhoods, with radius and intensity controls. | Existing renderer integrated; enhanced model standalone. |
| Bloom | Add highlight glow without changing the original RAW. The advanced module separates tight glow and wider veiling response. | Existing renderer integrated; advanced model standalone. |
| Custom LUTs | Import sRGB-to-sRGB `.cube` or `.sl3d` LUTs. Apply tetrahedral interpolation to the developed display-color values before the film stage. Retain floating-point LUT data on the high-precision desktop path. | Host-integrated. Camera LUT selection, memory budget and rendering still unverified. |
| Compact camera LUTs | Target compact 17^3 binary tables where measured RAM allows. A 17^3 8-bit RGB table occupies 14,739 bytes plus its 8-byte SL3D header. Higher-resolution LUTs remain desktop-oriented until evidence supports them on camera. | Format implemented; proposed camera policy, not hardware verified. |

The look contract is explicit: develop/fuse -> custom LUT -> film/spatial processing -> encode. A Film Lab spatial-only recipe adds grain, halation and bloom without applying the film's color look a second time. A standalone film recipe is intended to be used without the matching LUT. The latest high-precision TIFF path supports LUTs but not yet spatial film processing. Linear DNG is intentionally ungraded and refuses creative LUTs.

Cinema log LUTs require the corresponding input transform; the current desktop pipeline refuses declared non-sRGB LUTs rather than silently misapplying them. A conventional 3D LUT cannot reproduce grain, spatial glow, lens behavior or a complete physical film process.

[Advanced film implementation](https://github.com/NVCLOC/silver-lantern/blob/614cabc/docs/EXPERIMENTAL_FILM.md) and [integrated look order](https://github.com/NVCLOC/silver-lantern/blob/e25c033/docs/DESKTOP_PIPELINE.md).

## 5. Exposure, Low Light and Fusion

All computational modes operate on the preserved CR2 originals. Stock capture remains responsible for taking photographs; the SL acquisition workflow and capture notifications are not yet established on the camera. The intended camera UI will expose modes only when their prerequisites and resource budgets are satisfied.

| Feature | User workflow and algorithm | Status |
| --- | --- | --- |
| Multiple exposure | Select a sequence and blend in linear light using average, add, lighten, darken or weighted composition. Intentional creative blending need not align the subject. | Host-integrated; camera acquisition and development blocked. |
| Automatic registration | Estimate global subpixel translation and rotation from reduced-resolution luminance proxies, normalize exposure for matching, and identify local motion. Cache transforms and reject unreliable frames. | Host-integrated. Controlled warps and real RAW decoding tested; genuine matched handheld bursts still needed. |
| Multi-frame low light | Capture several exposures of a scene. Align them, combine reliable samples with noise/confidence weights, reject outliers and moving regions, and preserve reference detail. | Host-integrated; camera processing and real burst quality pending. |
| Super-resolution | Use subpixel differences between aligned exposures to reconstruct a denser image grid. Shift-and-add plus iterative back-projection, sensor PSF modeling and regularization produce the result; reject invalid contributors. | Host-integrated CPU path; true optical resolution gain on real matched captures is not established. |
| HDR | Combine differently exposed frames as exposure-normalized scene radiance, weighting unclipped reliable pixels and rejecting moving content. Tone-map for a viewable result or retain high-precision radiance for further processing. | Standalone module, 528 host checks reported. Desktop bridge integration remains open (R-74 on the desktop branch). |
| Exposure rejection | Review the sequence, restore/reject frames manually, and automatically exclude low-confidence or moving areas from registered modes. Keep all source files intact. | Host-integrated; camera UI pending. |
| Vulkan acceleration | Offload expensive super-resolution compute stages on compatible desktop GPUs; use CPU fallback when unavailable. | Standalone RTX 4060/Radeon/lavapipe validation; current desktop bridge uses CPU (desktop R-75). Benchmark speedups are not full RAW development timings. |

### Fusion output resolutions

The user chooses a reconstruction scale rather than assuming a particular sensor detail gain. Nominal 3504 x 2336 capture geometry yields approximately 8.2 MP at native scale, 18.4 MP at 1.5x, 32.7 MP at 2x and 73.7 MP at 3x. Actual output dimensions depend on the active-area crop, rounding and reconstruction geometry. The 3x mode is experimental and desktop-only. Higher pixel count does not prove additional optical detail. In-camera scales must be independently qualified and may be reduced or disabled according to resource limits.

## 6. Exposure count policy and Silver Lantern Negative

**Camera target policy:** development accepts at most eight exposures. For multi-frame acquisition, the user chooses exactly one output operation:

- **Develop:** process one to eight source exposures on-camera, producing a separate image.
- **Export SLN:** preserve a sequence of two to 64 original CR2 exposures without applying film effects, alignment, denoising, HDR or super-resolution.

Above eight exposures, SLN export is mandatory; do not silently develop the sequence, or both develop and export it. Typical multi-frame presets can be 2, 4, 8, 16, 32 and 64, with the larger presets export-only. Additional limits can be imposed by available storage, battery state and verified camera capability. These are product requirements, not currently working camera acquisition features.

**Desktop policy:** directly develop one to 64 loose CR2 files; registered multi-frame modes require at least two. An SLN is optional for any eligible sequence, not required for nine or more desktop inputs. Split larger sequences into jobs within the current module limit.

### SLN container

SLN (Silver Lantern Negative) is a lossless sequence container, not a merged or developed RAW image. Its records contain complete original CR2 payloads, capture metadata, per-entry SHA-256 and an index. Export incrementally using bounded I/O, verify the container before publication, and recover complete intact records into a new file if an interrupted trailer leaves recoverable data. Original CR2s are retained; recovery never overwrites the damaged source.

Desktop SLN import, export, indexing, extraction, checksum validation and interrupted-container recovery are host-integrated. Camera-side packaging, capacity checks, file interlocks and interruption behavior still require qualification. No SLN export is implied merely because a camera development job fails.

## 7. Develop and Digital Darkroom

The desktop application is an independent Windows/Linux workflow, not a camera payload.

| Feature | How it works | Status |
| --- | --- | --- |
| Import | Drag CR2 files/folders or open an SLN; file pickers remain available when drag-and-drop is unsupported. Index exposures and verify container records. | Host-integrated. |
| Exposure browser | Show metadata, thumbnails and selection. Keep reject/restore flags and recipe choices in a versioned sidecar. | Host-integrated. |
| Registered preview | Generate reduced-resolution proxies; estimate and cache alignment, mask local motion and reuse the registration when a look changes. Cancel superseded preview jobs. | Host-integrated. |
| Before/after inspection | Display neutral composite and processed image with a draggable split; allow inspection of a single selected exposure. | Host-integrated. |
| Super-resolution preview | Show the registered proxy composite while editing; full reconstruction runs on final export, so proxy preview does not establish reconstructed detail. | Host-integrated with limitation. |
| Non-destructive development | Select source, blend/fusion mode, optional sensor profile, LUT and film settings. Write a new output; preserve all original sources. | Host-integrated. |
| JPEG and 8-bit TIFF | Encode the developed and graded display image; TIFF is uncompressed RGB. | Host-integrated. |
| 16-bit TIFF | Develop directly from RAW into high-precision linear values, then encode sRGB with ICC metadata and optional float LUT. Do not upscale an existing 8-bit result. | Host-integrated for single or blended sources; registered fusion and spatial film rendering at this bit depth remain open. |
| Linear DNG | Export demosaiced high-precision scene-linear camera data with DNG color/WB/EXIF metadata, without the creative grade. | Host-integrated experimental; interoperability tested with independent readers, not universal editor certification. |
| Scratch and resumable jobs | Layered tile storage and checksummed journals preserve completed fusion bands. Retry identical source/fusion settings to resume validated work; reject incompatible caches. | Host-integrated registered desktop development. |
| Progress and cancellation | Show preparation, development and output stages. Cancel safely, clean incomplete final output and retain verified resumable state as appropriate. | Host-integrated. |
| Safe output publication | Publish a completed image from a sibling temporary file only after successful rendering. Refuse failure cases rather than replacing originals or advertising partial output. | Host-integrated. |

Latest recorded full-resolution host benchmarks: 0.47 s / 18.7 MiB for one 16-bit TIFF; 6.17 s / 112 MiB for 16 exposures; 10.3 s / 245 MiB for nine-frame denoise; 105 s / 118 MiB for four-frame 2x CPU super-resolution. These are reported measurements on the tested host, not camera estimates or guarantees.

See [desktop workflow](https://github.com/NVCLOC/silver-lantern/blob/e25c033/desktop/README.md) and [pipeline](https://github.com/NVCLOC/silver-lantern/blob/e25c033/docs/DESKTOP_PIPELINE.md).

## 8. Film Lab agent skill

T3 Code agents use the `silver-lantern-film-lab` skill and its local Python numerical tools. The intended experience is conversational darkroom work, with precise technical reports available separately.

| Feature | How it works | Status |
| --- | --- | --- |
| Named film stock | Research stock generation, processing and reference data; select or fit a continuous color transform. Nine stock models are bundled; other stocks require research. Label approximations. | Skill and tools implemented; local installation and accuracy require confirmation. |
| Reference image | Analyze supplied photographs numerically and visually. Estimate transferable tonal and color characteristics while accounting for lighting and subject ambiguity. | Implemented toolkit; a single unpaired reference cannot identify a unique LUT. |
| Paired reference fitting | Fit a regularized transformation to corresponding original/graded pixels, account for clipping and outliers, and validate on independent samples. | Implemented toolkit; numerical and photographic validation scope must be reported for each look. |
| Natural-language looks | Translate creative requests into continuous tone/color parameters, synthesize a LUT and render comparisons. | Implemented toolkit. |
| Conversational refinement | Create a new version for each adjustment, retaining previous LUTs and recording parameter differences. | Implemented toolkit. |
| Export and conversion | Generate 17^3, 33^3 and 65^3 .cube LUTs from one transform; convert to the engine's 8-bit SL3D binary with explicit quantization and channel order. | Implemented toolkit; camera compatibility unverified. |
| Companion recipes | Export spatial-only or standalone film recipes, plus color-space metadata and provenance. | Implemented toolkit; desktop look contract documented. |
| Validation and proofs | Provide color-chart tests, tone curves, before/after images, contact sheets, confidence limits and a generation report. Use real supplied photos or legitimate fixtures for visual comparisons. | Implemented tooling; no assertion of exact film reproduction or verified local skill discovery. |

The T3 skill is independent of Silver Lantern's camera deployment. It must not create artificial calibration evidence, redistribute proprietary LUTs or claim exact film-stock reproduction from insufficient references. See the [skill specification](https://github.com/NVCLOC/silver-lantern/blob/7a5cce6/.agents/skills/silver-lantern-film-lab/SKILL.md).

## 9. Candidate future features (not release commitments)

These were proposed for further consideration, not assigned as guaranteed functionality:

| Feature | Proposed operation |
| --- | --- |
| Focus stacking | Select frames focused at different distances, align them and merge sharp regions with confidence-aware transitions. |
| Astrophotography stacking | Align stars, combine light frames, and optionally apply matched dark/flat calibration frames; reject outliers. |
| Long-exposure simulation | Blend a temporal series to approximate motion blur or light trails without claiming a continuous exposure. |
| Panorama stitching | Match overlapping frames, solve transforms, project and blend seams into a larger output. |
| Automatic best-frame selection | Score sharpness, clipping and confidence, and recommend or reject weak frames with user override. |
| Dust mapping | Identify persistent artifacts from suitable calibration images and apply optional non-destructive corrections. |
| Lens correction | Apply measured or licensed distortion, vignetting and chromatic aberration profiles. |
| Recipe library | Organize, version and exchange compatible LUTs and film recipes with provenance. |
| Batch development | Queue independent desktop jobs, preserving individual settings, error reporting and original inputs. |

## 10. Release order and acceptance

1. **Minimal camera alpha:** establish native loading, stock-compatible startup, normal shooting and playback, verified stock fallback, resource ownership, shutdown and JUMP menu operation. Disable unqualified photography controls.
2. **Camera photographic alpha:** correct the camera CR2 slice path with an explicit reviewed re-freeze; verify read-only input, separate JPEG output, memory accounting and a single film-development workflow on genuine captures.
3. **Camera computational features:** qualify capture notification, exposure selection, one-job development, cancellation, storage and battery handling, SLN export/recovery, then low-light and Fusion modes within measured limits.
4. **Desktop iteration (independent):** integrate standalone HDR, Vulkan and enhanced film modules; extend registered high-precision fusion and film rendering; validate genuine matched bursts, optical resolution and film color quality; check Film Lab installation and interoperability.
5. **Optional research:** Live View and other proposed features remain gated by model-specific evidence and safe supported operating conditions.

Every new camera feature requires physical evidence and appropriate release review; every photographic quality claim requires relevant reference captures. The 37-file frozen alpha surface and existing release gates remain unchanged by this document. Do not treat this feature catalog as deployment instructions.

## Maintenance

Update feature status only after inspecting the relevant branch and verification ledger. Keep intended behavior, implemented scope and measured evidence separate. Resolve duplicate risk identifiers during coordinator integration, retaining platform R-62/R-63 and the desktop branch's reconciled risk references where appropriate. Do not infer availability from a source file, branch name or passing mock alone.
