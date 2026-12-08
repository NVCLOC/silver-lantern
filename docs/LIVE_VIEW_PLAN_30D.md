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

## S4 trace: from the MPU to the engine (2026-12-07, `[RE]`)

Traced by disassembling the 1.0.6 ROM (function starts; `lv_scan.py` lists the string loads
inside them). Nothing here has run.

| Step | Address | What the code does |
|---|---|---|
| MPU message in | `IFControl 0xFF81DA80(class, data, len)` | Allocates `len` bytes (`0xFFB17F1C`), stores `len - 1` in byte 0 and copies `len - 1` bytes of `data` after it. It posts `{4, class, copy}` to MainCtrl's queue (`*0x2AF20`) through `PostMainMessage 0xFF81B5E4`. For class `0x83` with `data[0] ∉ {1,2}` it then tail-calls `0xFF8116E4` |
| MainCtrl dispatch | `0xFF823EF0(act, msg)` | Type-4 messages index the table at `0xFF823DF4` by `act - 0x80` (acts `0x80..0x8B`), logged as `"\t act:%04d"` |
| Live View start (act `0x83`) | `0xFF824044` → `0xFF821E74(copy + 1)` | `p = copy + 1` is the original `data`; the handler reads 4 bytes, so `len ≥ 5`. `p[0] ∈ {1,2}` (else no start) is stored at `[0xFF98+4]`; the Tv code `(p[2]-0x48)>>3` at `[0xFF98]`; `p[1]` and `p[3]` as halfwords at `[0xFF98+0x10]` and `[0xFF98+0x12]`. If `[0x27720] != 0` it defers (state `0x200`; `0xFF822004` runs later from `0xFF81ECBC`). Otherwise it allocates 12.16 MB (`0xFF93ECE0(0xC29238, 3)`, handle at `[0xFFAC]`), calls `LiveviewImage 0xFFA06120(&0xFF98)`, then `0xFF81F20C(0)` (`"[MAIN] inhibit release"`, MPU `0x55`), and sets `[0x27160] = 0x400`. On failure: state 8 |
| Live View stop (act `0x84`) | `0xFF8240A8` → `0xFF822100` | `0xFFA06388(0xFF822484)`, frees the handle (`0xFF93EED4`), state 2 |
| Engine | `LiveviewImage 0xFFA06120`, task `0xFFA062B8`, init `0xFFA060C8` | Copies 4 words to `0x265A0`, sets `0x1B4B4 = 0xC0220098` and `0x1B4B8 = 0xC0223038`, creates semaphore `"LiveviewImage"`, starts the pass (`0xFFB171C0(0, 0x19, 0, 0xFFA05D20, 0)`). Init registers `SetLvFrameRateTime` and sets `[0x7024] = 0x32` |
| Key router | `[MC] LView Sw` in `0xFF822188` (acts `0xA3..0xA8`) | Calls `0xFFA06404`, which **on the 30D is an empty stub** (stores its argument and returns) |

**Finding.** The main CPU never commands the mirror or the shutter for Live View. On the 20Da the
MPU raises the mirror and opens the shutter, then sends class `0x83`. The 30D MPU firmware has
no such path that we know of, and the 30D's key route ends in an empty stub. Synthesizing act
`0x83` would start the readout engine with the mirror down and the shutter closed: a black
frame at best. Live View on the 30D therefore needs a source for the mechanical state.

**Sensor cleaning as the mechanical source (`[RE]`, not run).** The 30D's own manual sensor
cleaning is the only Canon path that raises the mirror and opens the shutter outside an
exposure. The main CPU only asks; the MPU moves the mirror and shutter. Traced in the 1.0.6 ROM
(RESEARCH §4an):

| Step | Address | What the code does |
|---|---|---|
| Menu item | `0xFF84FAE0` → `0xFF86823C` | `0xFF8260B0(0, 0xFF8682B4, [0x56BC])`, then GUI mode `0x24` (`0xFF825930(0x24, 0)`) |
| Mode `0x24` | MainCtrl table `0xFF81BD70`, handler `0xFF81C438` | `FFA66A18(0x62, 1, 0xB)`: an MPU send. Class `0x62` is sent only from modes `0x24`–`0x27`; mode `0x24` is requested only by this menu item |
| Checks | callback `0xFF8682B4` | Reads Canon properties `0x61` and `0x64`, then shows error `0x9C` (likely "Cannot clean sensor") or opens `MnSensorClean 0xFF8683D8` (handler `0xFF867FC4`) |
| OK | `0xFF868158` | `0xFF825930(0x13, 0)`, sleep 200 ms, `0xFF825930(0, 0)`. This is the only request for mode `0x13` in the ROM |
| Mode `0x13` | handler `0xFF81C210` | ReqGuiLock: the lock path sends MPU `0x60 {1, 0}` and sets `[0x1CA4] = 1` (`0xFF81C340` → `0xFF81C6C8`). The unlock path clears it (`0xFF81C2E8`). `[0x1CA4]` holds only 0 or 1; its readers are `0xFF81B8E4` and `0xFF81CD00` |

So `[0x1CA4] == 1` is a unique, Canon-maintained sign that the owner pressed OK in the sensor
cleaning dialog. Whether the sensor, the TG and the readout clocks run in that state, and
whether MainCtrl accepts act `0x83` there, are unknown. Only the camera can answer, which is
what E1 is for.

### E1: the Live View probe (implemented, `[SRC]` `[EMU]`; the first camera run loaded nothing)

E1 needs its M1 self-review in VERIFICATION.md (recorded) and the owner present. Nothing writes
the bootflag or flash (M4 untouched); a battery pull recovers.

- **Arm.** The Live View page has a third row, **Live View test** (`LV TEST`). SET toggles
  `Off`/`Armed` (resident byte `q7_ui_state.lv_probe`). Starting a Develop job disarms it.
- **Trigger.** With no Silver Lantern panel open, the resident tick runs the module's develop
  entry once when `lv_probe == 1` and `[0x1CA4] == 1`, and only when the card can be locked.
  The first camera run (2026-12-08) showed `ARMED`, then the mirror rose and the LCD went off,
  and no record appeared: cleaning turns the display off (`0xFF81CD00` → `0xFF8496F4` sets
  `[0x8E78]`), and the card lock then still required Canon's screen to be up. Since E1b, while
  the probe is armed and `[0x1CA4]` is set, the lock skips Canon's screen checks (GUI mode,
  window, display and suspension flags) and keeps the card-safety ones: recorder parked,
  capture idle, the card not taken, the guest live and not powering off. No panel can open
  then, because the display is off. A refused lock leaves the probe armed for the next tick.
  The module disarms `lv_probe` before any check can fail, so a refused or failed probe never
  runs again.
- **Probe** (`payload/q7/lvprobe.c`). Checks 12 ROM words first. Snapshots 16 Canon words, waits
  1.5 s for the MPU and snapshots again. If the lock dropped or Live View is already busy, it
  records `NOT_CLEANING` and posts nothing. Otherwise it calls Canon's `IFControl(0x83, {1, 0,
  0x60, 0}, 5)`: mode 1, Tv code `0x60` (1/30 s, index 3). `p[1]` and `p[3]` only reach two
  halfwords that `LiveviewImage` does not copy. It waits up to 10 s for MainCtrl's state:
  `0x400` → `LIVE`, `8` → `START_FAILED`, else `NO_START`. When `LIVE`, it waits 1 s, then
  dumps 1 MiB from the buffer at `[0xFFA4]`, read through the uncached alias, only if that
  address is 32-byte aligned and inside `[1 MiB, 31 MiB]`. If Live View stopped or the
  buffer moved during the dump, it sets the `STALE` flag (`0x100`) in the result. Then it posts
  `IFControl(0x84, {0}, 2)` (act `0x84` ignores its data) and waits up to 2 s for the stop.
  The stop is skipped only after a refused start (state 8). MainCtrl's queue is FIFO, so a
  start still queued after the 10 s wait is handled before the stop. If MainCtrl refuses
  such a late start, the stop takes Canon's own idle-stop path. The stop handler
  `0xFF822100` stops state `0x400` and cancels a deferred `0x200`. With nothing running, act
  `0x84` rewrites MainCtrl's state (`0xFF824134`), which is why a refused start gets no stop.
  Every card call follows a session check. After a loss, no further card call is made, not
  even the close, and the stop is still posted.
- **Record** `A:/SL/LVPRBnn.BIN` (first free of 00–99, append-only). It holds `q8_lvp_head`
  (`payload/q7/lvprobe.h`) as it stood while live, then the dump, then the final header after
  the stop. The snapshots are: MainCtrl state, GUI mode, lock, lock count, busy, LCD, the
  `0xFF98` parameter block, the memory-suite handle, and `LiveviewImage`'s copy.

**Owner procedure** (one attempt per session; a fully charged battery, since Canon refuses
cleaning on a low one; lens attached with the cap off, pointed at a lit scene; mirror and
shutter cycles counted):

1. JUMP → Live View → dial to **Live View test** → SET until it shows **Armed** → JUMP to close.
2. MENU → **Sensor cleaning** → OK, as Canon's manual describes. Canon raises the mirror.
3. Wait 30 s (the probe takes at most about 20 s). Do not press the shutter button.
4. Turn the camera off. Canon lowers the mirror and ends the cleaning.
5. Read `A:/SL/LVPRBnn.BIN` from the card and send it for analysis. If no file exists, the
   probe did not run (resident not stepping during cleaning, or card access refused), and that
   is itself a result.

Evidence ladder: a header with `LIVE` and a non-constant dump is `[EXEC]` for the readout. A
displayed live picture is `[FEAT]`. Until then Live View stays **not working** (R-07).

## Film preview on the live picture (`[SRC]` `[HOST]` `[EMU]`)

The Live View page has a **Film preview** row, Off by default (`q7_ui_state.lv_film`, offset
`0x52`). `Q8_OP_LV_FILM` (`payload/q7/lvfilm.c`) filters a YUV 4:2:2 frame in place with the
stock chosen in the Develop menu.

- **Model.** A Live View frame is Canon's rendering. Q8's STD render is the model of it. Each
  display code is taken back to linear through the inverse of STD's encode (code 0 stays
  black), then rendered by the stock's own per-pixel path (`q8_job_encode`, `q8_look_lut`,
  `sl_film_pixel`), the same path as the Develop Lab.
- **Table** (`engine/src/lv_film.c`). The render is reduced once to a 256-entry neutral tone
  plus, for 16 luma bands, a 33×33 chroma grid with a signed luma offset (about 87 KB).
  Each pixel pair costs one band lookup, a bilinear blend of packed U/V words, and two tone
  lookups. Grid points outside the gamut continue with unit slope, so STD is exact identity.
- **Not reproduced.** Grain, halation and bloom are spatial. CUBE needs its file and shows as
  STD.
- **Measured accuracy.** On 4 genuine 30D CR2s, the ARM module's output stays within 3.24
  codes mean (p99 ≤ 23) of the Develop Lab's render, for every stock except CINE800T. CINE800T's
  Lab render carries spatial halation (up to 9.0 mean). See `tools/lv_film_check.py` and
  VERIFICATION.md.
- **Cost.** The fit takes about 90 ms under qemu-arm (host wall clock, not a camera timing). It
  runs once per stock change. The aligned YUYV loop compiles to 84 ARM instructions per pixel
  pair. That is an estimate of about 7–11 M cycles for a 720×240 frame, before cache misses.
  It is not measured on the camera.
- **Unknowns.** The real Live View VRAM layout (YUYV or UYVY), its range (full or video), and
  its pitch are unverified. The call takes both layouts and both ranges, so S1/S4 can supply
  them without a format change.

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
