# CFW display proof of concept: "CFW" on the 30D LCD

Goal: show custom text ("CFW") on the rear LCD of an EOS 30D running firmware 1.0.6, with
nothing written to flash, NVRAM or the bootflag. Prepared 2026-11-30.

**Status: PASSED on hardware (2026-11-30).** The candidate `92fdf14b…b9a1` ran on the operator's
30D (fw 1.0.6). The LCD showed Canon's dialog box (yellow, about 560×200) with **CFW** on line 1
and lines 2–3 blank, as predicted in §1. Photo: `docs/evidence/cfw_lcd_2026-11-30.jpg`
(EXIF stripped).

Tag: `[FEAT]` custom LCD text on a physical 30D. Scope: the drawing was done by Canon's
unmodified flasher code, using our modified data (text and data index). No custom
*instructions* ran in this test, so the `[EXEC]` for this method still comes from the earlier
diagnostic payload. Recovery (power-off, reboot to 1.0.6, test shot) is to be confirmed by the
operator; record it here.

## 1. Method: reuse Canon's own updater GUI

Earlier attempts tried to find the display buffer and write pixels ourselves (`DRAW=1`), or to
restart Canon's main firmware (warm restart, cache hook). None got pixels on screen: the
framebuffer address was never found, and every restart froze or crashed.

This method takes a different route. Canon's 1.0.6 FIR contains a 1 MB **flasher**: a complete
VxWorks updater with its own LCD driver (`DispCon`, `LcdCon`, `Vram`), GUI widgets and a font.
It is what draws "Firmware update program / Update Firmware?" on this camera's LCD during an
official update. It runs in exactly the context our FIR code gets: loaded by the bootloader
at `0x800000`. So the display method is **Canon's own code, already run on this body**, and not
an assumption about DIGIC II hardware.

The build (`tools/cfw_fir.py`):

1. keeps the Canon header and the flasher **byte-exact**, except the three text lines of the
   flasher's "Error with update file." dialog: 55 bytes of string data, no code;
2. sets the version to `1.0.7`, so the camera offers the update;
3. replaces the 3.6 MB data section (main firmware image, resources) with a 24-byte data index
   whose stored checksum is deliberately wrong;
4. recomputes the whole-file checksum and re-encrypts.

On the camera, the flasher boots, checks the data index, finds the checksum wrong, and takes
**Canon's designed error path**: `InitializeGUI` → error dialog. That dialog is a 560×200 box
whose first line now reads **CFW**. Lines 2 and 3 are a single space each.

### Evidence chain (addresses are flasher RAM addresses, 1.0.6)

| Fact | Evidence | Tag |
|---|---|---|
| Bootloader loads the **whole FIR file** at `0x800000`, so flasher code starts at `0x800030` | every probed string (6) is referenced only at delta `0x30`; `0x801638` copies the header from `0x800000`, and `pDataIndexPos = 0x800000 + hdr[0x28]`; emulated control (below) reproduces Canon's checksum only under this layout | `[RE]`+`[EMU]` |
| FIR check `0x801624`: sums `hdr[0x10]+hdr[0x14]+0x14` bytes from index+4 and compares `~sum` with `index[0]`. Bit 0 of the result set means invalid | disassembly | `[RE]` |
| Invalid → `0x8012E0 InitializeGUI` → `0x801314 bl 0x801BAC` (create a 0x230×0xC8 window, draw callback `0x8019F0`) | disassembly | `[RE]` |
| `0x8019F0` draws three static strings `0x8019B4/0x8019CC/0x8019E4` (pool `0x801B98..A0`), copied with memcpy lengths 0x18/0x16/0xC. One code reference each | xref scan | `[RE]` |
| GUI resources come from a static table (`0x288C`), not the FIR data section. The data-directory pointer `0x55B8` is set only on success and read only by the valid/update path | xref scan of `0x55B8/0x5598/0x55A0` | `[RE]` |
| Font `HCanonGothic` (only `FNT` in the flasher, 20 px) has glyphs for `C`, `F`, `W`. Rendered offline from its bitmaps (10-byte record header, 3 bytes/row MSB-first): see §5 | `[RE]` |
| **No flash write is reachable on the error path.** Writes (`0x8042C8`, `0x8022A8(0xF8000000,…)`) are called only from message-task case 2. Message 2 is posted only by `0x8059F8`, called only from the confirm dialog's OK handler `0x804898`. That dialog is created only in case 1, and message 1 is posted only from `0x801558`, which is on the valid branch. MPU callbacks post only 5 (shutdown), 6 (cancel) and 7 (key relay) | full caller/xref trace | `[RE]` |
| Emulated `0x801624` (Unicorn, real flasher code, whole file at `0x800000`): **Canon's 1.0.6 FIR → 0 (valid)** (control); **CFW FIR → 1 (error path)** | `tools/cfw_fir.py` self-check, run on every build | `[EMU]` |

What is *not* proven offline: that the bootloader accepts this file size (earlier header-valid
FIRs of 392 B to 4.7 MB were all accepted), and the GUI/display bring-up itself. That bring-up
is Canon code that is identical up to the data check, and it ran on this camera during the
official 1.0.6 update. Only the physical test turns this into `[EXEC]`/`[FEAT]`.

## 2. Build and offline verification

```
python tools/cfw_fir.py <30d00106.fir> <30d00106 decrypted> artifacts/candidates/cfw/30D00107.FIR
```

The inputs are the operator's own Canon files. They are pinned by SHA-256, and the tool refuses
anything else. The keystream is derived as `enc ^ dec`, and its period (512·513) is checked.
Each build runs these self-checks and aborts on any failure:

- the output decrypts back to the intended image; ModelID is `0x80000234`; the whole-file
  checksum is valid; `data_off` is unchanged;
- the flasher differs from Canon's **only** inside the three dialog strings (55 bytes);
- the dialog's literal-pool words still point at those strings;
- emulated `0x801624`: Canon FIR returns valid, CFW FIR returns invalid, and both runs reach
  the return address. (An earlier draft hit the instruction cap mid-loop; the PC assert now
  catches that.)

## 3. Candidate

| Field | Value |
|---|---|
| File | `30D00107.FIR` (copy in `artifacts/candidates/cfw/`, git-ignored) |
| Size | 1,067,464 B |
| SHA-256 | `92fdf14bfc2a9eb8d8d4d43728ee8949da331416df0679edbdec58bab6fbb9a1` |
| Header | ModelID `0x80000234`, version `1.0.7`, `data_off` `0x1049B0` (same as Canon) |
| CF card | deployed to `E:\30D00107.FIR` 2026-11-30, hash verified; it replaced the isolation candidate `349bb475…` (still kept in `artifacts/candidates/isolation/`); DCIM untouched |

## 4. Physical test procedure

Preconditions: 30D on 1.0.6; fully charged battery (or AC adapter); the card holds only this
`30D00107.FIR` (plus DCIM). Keep Canon's official `30d00106.fir` on the computer for recovery.

1. Power on and press **MENU** → **Firmware Ver. 1.0.6** → **SET**. The camera offers
   1.0.6 → 1.0.7. Select **OK**.
2. The screen changes as the camera hands over to the updater. Wait up to about 30 s.
3. **Expected:** a dialog box with **CFW** on its first line and the rest blank. This is the
   pass condition. Photograph it if you can.
4. To end the test, set the power switch to **OFF**. If the camera doesn't respond within
   about 10 s, **remove the battery** (proven recovery on this body).
5. Power back on with the card still in: the camera should boot normally and still show
   **1.0.6**. Take one photo to confirm normal operation.
6. Remove the FIR from the card (or format the card) when finished.

Record: what was on the LCD and how long it took, whether the power switch worked or the
battery had to come out, the firmware version after reboot, and whether a test shot worked.

| Outcome | Meaning |
|---|---|
| Box reads **CFW** | **Pass.** `[EXEC]` + `[FEAT]` (custom LCD text). |
| Canon's "Error with update file" text | Not our image. Re-check the card hash. |
| Camera refuses the file / "update file error" before the handover | Bootloader rejected the file (size?). Nothing ran; nothing written. |
| Black LCD, CF lamp off | Flasher didn't reach the GUI. Pull the battery. Nothing written (the write path needs messages 1 then 2, §1). |
| Box drawn with odd glyphs | Font path works, so the method works; report it. |

Stop and report if the camera doesn't boot normally after battery removal, or if any `Err`
code appears.

## 5. What "CFW" renders as (from the flasher's font, offline)

```
.......########..........##################.####.....####.....####
....##############.......##################.####.....####.....####
...#####......#####......####................###.....####.....###.
..####.........#####.....####................###....######....###.
..####..........####.....####................####...######...####.
.####....................####.................###...##..##...###..
.####....................####.................###...##..##...###..
.####....................#################....###..###..###..###..
.####....................#################....###..###..###..###..
.####....................####..................##..##....##..##...
.####....................####..................###.##....##.###...
..####..........####.....####..................######....######...
..####.........#####.....####..................######....######...
...#####......#####......####...................####......####....
....##############.......####...................####......####....
.......########..........####...................####......####....
```

## 6. Building on this

- **Change the text:** edit `TEXT` in `tools/cfw_fir.py`. Each line must fit its original length
  (23/21/11 chars), and only glyphs in `HCanonGothic` will render. Printable ASCII `0x20–0x7E`
  is all present.
- **Run code with a working display:** the flasher's GUI is live once `InitializeGUI` returns.
  The next step is to replace the dialog draw callback (`0x8019F0`) with our own code that calls
  the same text primitive `0x88BDB0(win, ?, x, y, str, font, 0, 0)`. That is a code patch,
  which needs a fresh review.
- **Load-address correction for all earlier payloads:** FIR file offset 0 is at RAM `0x800000`,
  so code placed after the 0x30-byte header runs at **`0x800030`**, not `0x800000`.
  `payload/*/link.ld` link at `0x800000`. That is harmless for position-independent code (the
  diagnostic, the isolation build, and the runtime's self-copy), but the resident build holds 6
  absolute self-pointers (e.g. `0x8002A8`, `0x8001B4`) that would be 0x30 bytes off at run
  time. This is a plausible, untested contributor to the resident crash (§9a2 of
  `RUNTIME_FAILURE_DIAGNOSIS.md`).

## 7. Review note

AGENTS.md requires a Skeptic subagent pass before a payload goes to physical test (M1). For this
task the user explicitly said not to spawn subagents, so the lead ran the Skeptic checklist
itself:

- hardware assumptions: none new; the display is driven by Canon's 30D flasher;
- addresses: each one is cross-checked by xref, and the load layout by an emulated control
  that reproduces Canon's checksum;
- related-model claims: none;
- performance: none;
- flash safety: proved by a message-flow trace, and the data needed for a write is absent;
- mocks: the emulation runs Canon's real code on the real image, with a positive control;
- tags: no `[EXEC]` is claimed yet.

An independent Skeptic pass is still recommended before any code-patching follow-up.
