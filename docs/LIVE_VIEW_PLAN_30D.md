# Live View and the full-colour image plane on the EOS 30D: research scaffold

**Evidence:** `[RE]` addresses from the 1.0.6 ROM (`tools/lv_scan.py`). Nothing here has run on a
camera. Host or emulator success is not evidence of camera behaviour (AGENTS.md).

## Goal

1. **Full-colour, undithered pictures in Silver Lantern.** Silver Lantern currently draws in
   Canon's 4-bit bitmap overlay: 720×240, with a 16-entry YUV palette (`0xFFA1173C`,
   RESEARCH §4aa, §4ak). The menus fit in 16 flat colours. Photo previews do not: they must
   either dither or posterize. Canon's playback draws photos in a separate YUV image plane
   (VRAM) with no palette. Drawing previews there removes the 16-colour limit.
2. **Live View.** RESEARCH §3 found the 20Da's Live View engine in the 30D 1.0.6 ROM. Canon
   only exposed it on the 20Da, as a 5× or 10× centre crop for manual focus, limited to
   about 30 s with the mirror up and the shutter open. Full-field composition at a usable
   frame rate is not demonstrated (R-07). A live picture would also be displayed through the
   image plane, so step 1 is a prerequisite.

## ROM anchors (regenerate with `python3 tools/lv_scan.py ROM`)

| Area | Anchor | Address | What to trace |
|---|---|---|---|
| Image plane | `CreateVram` / `DeleteVram` (PB IM, private) | `0xFF862B5C` / `0xFF862CF8` | VRAM allocation, size, YUV layout, and whether it is double-buffered |
| Image plane | `DrawImageToVram` (PB IM, public) | `0xFF862FCC`, `0xFF863370` | How playback puts a decoded photo on screen; its arguments |
| Image plane | `SetImageVramParameter`, `SetYuvColorParameter` (public) | `0xFF864DC0`, `0xFF864E04` | Geometry and colour setup of the plane |
| Image plane | `RefreshImageVram`, `CopyCurrentDisplayVramToIdleVram` | `0xFF8636C8`, `0xFF862614` | Display flip and idle-buffer handling |
| Image plane | `SyncroClearImagePlayVram` (public) | `0xFF864708` | Clearing the plane when playback ends |
| Image plane | `GetYuvImage` (event proc) | `0xFF813AC8` | A registered way to read a YUV image (caller `0xFF817E8C`) |
| Live View | `[MC] LView Sw` logged by MainCtrl | `0xFF822188` | MainCtrl's Live View switch: event, MPU messages, mirror and shutter |
| Live View | `SetLvFrameRateTime` (event proc) | `0xFFA06068` | Frame period; registered by `0xFFA060CC` |
| Live View | `LiveviewImage`, `Liveview` | `0xFFA06124`, `0xFFA062BC` | Engine entry and task |
| Live View | `LiveviewImagePass.c`, `LiveviewImagePass` | `0xFFA07D48`, `0xFFA083D4` | The image pass: readout window, buffers, completion callback |
| Live View | `RawToVramPass` | `0xFFA09E9C` | Sensor RAW to display VRAM: where a frame would reach the image plane |
| Live View | `DummyLiveviewPass` | `0xFFA0BBC4` | A no-sensor variant that may be safe to exercise first |
| Sensor | `SelectTgTable`, `SetTgTableData`, `PrintTgTableData` (event procs) | `0xFFB0B4D8`, `0xFFB0C988`, `0xFFB0B5D8` | Timing-generator tables: readout modes, crop, and any reduced full-field mode |
| Unknown | `TransferMirrorScreen` (event proc) | `0xFF930C90` | May mean screen mirroring, not the reflex mirror. Confirm before using |

## Stages and gates

| Stage | Work | Evidence | Gate before the next stage |
|---|---|---|---|
| S0 | Map anchors (this file, `tools/lv_scan.py --self-test`). | `[RE]` | Done when the anchors are listed |
| S1 | Trace the image plane: VRAM address, pixel format (YUV 4:2:2 expected, unverified), pitch, buffers and flip. Write the result to RESEARCH as a new section. | `[RE]` | Every claimed field traced to code |
| S2 | In the Unicorn fixture (`tools/r78_check.py`), call the playback VRAM path with a known YUV test pattern and log every MMIO write. | `[EMU]` | No unexplained hardware writes |
| S3 | A module call that draws a full-colour test card in the image plane during a Silver Lantern session, then restores Canon's state. Use it for Develop Lab and VIEW previews: full colour, no dither. | `[EMU]`, then M1 review, then `[EXEC]` | M1 self-review in VERIFICATION.md before any camera run |
| S4 | Trace the Live View chain from `[MC] LView Sw`: MPU messages (mirror up, shutter open), TG table, `LiveviewImagePass`, `RawToVramPass`, completion callbacks. Run it in emulation with MMIO logging. | `[RE]` `[EMU]` | All mechanical and sensor side effects listed |
| S5 | One-frame camera experiment, using the 20Da limits: Canon's own mirror and shutter sequence, one frame to RAM, measure the readout window, at most 30 s, abort on half-shutter or power. | M1, then `[EXEC]` | Owner present; nothing persistent written |
| S6 | Sustained preview into the image plane from S3. Measure frame rate, crop and heat. Claim composition Live View only if a full-field readout exists. | `[FEAT]` | R-07 updated with measured limits |

## Safety rules for every Live View step

- Mirror and shutter cycles wear the camera. Count them in every experiment log.
- The sensor heats up when exposed. Canon's 20Da limit was about 30 s. Keep it until measured.
- Nothing writes flash or the bootflag. A battery pull must always recover the camera (M4 untouched).
- Half-shutter, capture, MENU, PLAY and power-off must abort at once and hand control back to Canon.
- No simulated picture is ever presented as Live View (RESEARCH §3).

## Tools

- `tools/lv_scan.py ROM` prints the Live View and image-plane map: event procedures and their
  BL callers, strings and the functions that load them. `--self-test` checks the anchors and
  rejects a ROM copy with the Live View strings blanked. The report quotes Canon debug strings,
  so generate it locally and do not commit it.
- Next tool, for S2: an MMIO write logger for the r78 Unicorn fixture.
