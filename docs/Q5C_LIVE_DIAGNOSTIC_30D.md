# Q5c — EOS 30D 1.0.6 live diagnostic and corrected JUMP panel

Status: `[SRC]` `[RE]` `[EMU]` `[HOST]`. Not yet run on the camera. Release gates stay
`WITHHELD`.

Q5 and Q5b loaded and started `sl_task` on the camera (Q4 proved the loader `[EXEC]`), but
the JUMP panel never opened. Q5c fixes the three remaining display assumptions that the
1.0.6 ROM disproves (`RESEARCH.md` §4aa) and adds a live, RAM-only diagnostic. If the panel
still does not open, the diagnostic shows why on the camera's own screen.

## 1. What changed from Q5b

| Q5b assumption | 1.0.6 ROM fact (`RESEARCH.md` §4aa) | Q5c |
|---|---|---|
| `[0x5C2C]` (half-height flag) must be 0, or the observer is never installed | GUI init stores 1 there once (`0xFF8250A0` `mov r0,#1`, `0xFF8250B4` `bl 0xFF92921C`), and nothing else writes it. The flag is 1 for the whole session. | Accepts 0 or 1. Uses it as the shift between window space and buffer rows. |
| Back context is 320/320/240 | `0xFF925F88(720, 480)` with the flag set builds a context with +4 = 721, +8 = 720, +0xC = 240 and 360-byte rows. The display device `0xFFA11C90` is 720×240 4bpp. | Requires 721/720/240. Draws 360-byte rows. The panel window is (72, 192, 576, 44) in Canon's 720×480 window space, which is rows 96–117 of the buffer. |
| Palette entries with flag 0 or 0xFF are both ink | The flag is an opacity level for Canon's encoder `0xFFA112F8`: `<= 0x3F` is transparent, `> 0xEF` is its top level. | Takes the darkest and lightest top-level entries, falling back to any non-transparent pair. |

The observer install no longer depends on the screen state. It installs once Canon's window
manager and IDLE background exist (it is passive and returns Canon's own value for every
command). Each JUMP is then checked against the guards one by one, and the guard set at
that JUMP is recorded.

## 2. Safety

- The whole image runs from RAM in the loader's 8 KiB reserve. Nothing writes flash, the
  bootflag, NVRAM, the CF card, or MPU state. Removing the card and powering on restores
  stock behaviour.
- The diagnostic only reads Canon state. Its one write outside the guest's own memory is
  the strip of pixels described below, in Canon's display buffer. It draws the strip only
  when all of these hold: the rear LCD is on (`[0x8D68] == 1`, `[0x8E78] == 0`), no capture
  is running (`CaptureEventFlag` idle), the front surface is the traced one (720/720/240,
  its buffer equal to the scan-out pointer `[0x1B900]`, inside SDRAM and outside the
  reserve), and the palette has a visible pair. Canon's next redraw of those rows replaces
  them.
- From the moment power-off starts (MainCtrl `0x5C`/its continuation, or ShootMain's
  shutdown request), sl_task stops drawing and stops touching the window manager.
- Q5c does not use the CF lamp. The single blink about one second after power-on comes from
  the loader (`boot.c`), as in Q4. It means `sl_task` was created.

## 3. Card

| Item | Value |
|---|---|
| Image | `D:\SilverLantern_Qual_014cfbf\card\Q5c_r78_fat16.img` (outside Git) |
| Size / layout | 67,108,864 B, `spc=16`, 8,057 clusters, strict FAT16 |
| Image SHA-256 | `a63037ed3b76493f9516ec6b4e5fa329b9d665a11209164b27f859e85244eb47` |
| Payload | `AUTOEXEC.BIN` = `r78_q5c.bin`, `7,740` B, SHA-256 `1445ac9d38f601d5d514d7e3e6182ad93827e921ae051a2c6fab82378444a4aa` (copies in the same folder) |

Write it as for Q5b (`docs/QUALIFICATION_SINGLE_CARD_30D.md`): Win32 Disk Imager as
administrator, and before every write check the target is the "ICSI IC1210 CF" disk of
2,004,516,864 bytes (`Get-Disk`). Never C:, D:, F:, G: or H:. Then read it back with
"Read Only Allocated Partitions" ticked to `card\Q5c_readback.img` and check:

```
python -I tools\card_readback_check.py D:\SilverLantern_Qual_014cfbf\card\Q5c_readback.img D:\SilverLantern_Qual_014cfbf\card\Q5c_r78_fat16.img D:\SilverLantern_Qual_014cfbf\card\r78_q5c.bin
```

It must print `OK`. Log `Q5c_readback` in `card\CARD_LOG.txt`.

## 4. Session (about 5 minutes)

Use only the physical controls: MENU, INFO., JUMP, SET, the Quick Control Dial and the Main
Dial. Photograph the rear LCD at each marked step (a phone photo is enough; the strip text
must be readable).

1. Card in, Mode Dial on P, power on. Expect one CF-lamp blink after about a second. The
   rear LCD stays dark (this is how the 30D sits in shooting mode).
2. Press **MENU**. Canon's menu appears and three lines of small text appear across the
   bottom of the screen. **Photo A.** Press MENU again to leave.
3. Press **JUMP** once. Expected: the rear LCD turns on and a framed panel reading
   **SILVER LANTERN** sits in the middle of the screen, with the three text lines at the
   bottom. **Photo B.**
4. Press **JUMP** again. The panel closes and the LCD goes dark again.
5. If step 3 showed no panel, press **INFO.** (or MENU) to light the screen and take
   **Photo C** of the strip. The `Q:` field records why that JUMP was refused (§5).
6. Stock check: take one picture, play it back, open and close MENU, then turn the power
   switch off. Note any freeze, error or Err code.
7. Read the card back (allocated only) to `card\Q5c_after.img` and run the same
   `card_readback_check` as in §3. Then write `card\B0_card.img` back before normal use.

Report: the photos, whether the panel appeared, and anything unexpected. The strip is the
evidence; the panel alone is not.

## 5. Reading the strip

All numbers are hexadecimal. Fields separated by `/` are a group.

**Line 1:** `SL Q5C T:tttt I:i J:jj/aa C:cccc K:kkkkkkkk R:r`

| Field | Meaning |
|---|---|
| `T` | sl_task passes (about 10 per second). If it is not increasing, the task stopped. |
| `I` | Observer state: 0 waiting for Canon's window manager and IDLE background, 1 installed, 2 ROM fingerprint mismatch (not 1.0.6; Q5c stays passive). |
| `J` | JUMPs seen / JUMPs accepted. |
| `C`, `K` | Commands the observer has seen through CtrlSrv, and the last one. JUMP is `00000810`. |
| `R` | Last panel result: 0 none yet, 1 opened, 2 LCD wake timed out (3 s), 3 refused at open (state changed, lock busy, or heap), 4 no display-power flag, 5 closed. |

**Line 2:** `G:gggg Q:qqqq M:m L:od S:sb H:h F:fff N:nn`

| Field | Meaning |
|---|---|
| `G` | Guard bits now (table below). 0 means a JUMP now would open the panel. |
| `Q` | Guard bits at the last JUMP. |
| `M` | Canon GUI mode `[0x1E90]` (0 = shooting screen). |
| `L` | `[0x8D68]` LCD on, then `[0x8E78]` LCD disabled. |
| `S` | `[0x5C74]` redraw suspended, then `[0x5C6C]` blit suspended. |
| `H` | `[0x5C2C]` half-height flag. Expected 1. |
| `F` | CaptureEventFlag bits. `10C`/`10E` idle, `10D` capture. `FFF` = flag unreadable. |
| `N` | Palette entries at Canon's top opacity level (flag > 0xEF). |

**Line 3:** `X:sss/www/rrr B:bbbbbbbb V:vvvvvvvv D:dd/bb/r`

| Field | Meaning |
|---|---|
| `X` | Back context stride / width / rows. Expected `2D1/2D0/0F0` (721/720/240). |
| `B` | Back buffer address. Expected `1xxxxxxx`: Canon's allocator `0xFFB28BE8` returns the uncached SDRAM alias. |
| `V` | Scan-out pointer `[0x1B900]`. |
| `D` | Completed panel draws / blocked draws / last block reason (1 state changed during the draw, 2 back context, 3 no visible palette pair). |

**Guard bits** (`G`, `Q`; add the values that apply):

| Bit | Name | Set when |
|---|---|---|
| `0001` | retired | the guest gave up for this boot (lost its observer slot or window) |
| `0002` | power | power-off in progress |
| `0004` | mode | `M` is not 0 (MENU, INFO, playback, a dialog) |
| `0008` | LCD disabled | `[0x8E78] != 0` (capture blanking) |
| `0010` | suspended | `[0x5C74] != 0` |
| `0020` | blit | `[0x5C6C] != 0` |
| `0040` | half-height | `[0x5C2C] > 1` |
| `0080` | hold | CtrlSrv command hold `[0x597C]` set |
| `0100` | manager | window manager not bound (always set before `I:1`) |
| `0200` | context | back context not 721/720/240 or its buffer is out of range |
| `0400` | background | the IDLE background window is not the traced 720×(240 << H) one |
| `0800` | stack | another window is above the background (or above the panel) |
| `1000` | capture | CaptureEventFlag not idle |

On the menu screen (`Photo A`), `G` is expected to show at least `0004`. What matters
there is the rest: `I:1`, `H:1`, `X:2D1/2D0/0F0`, a plausible `B` and `V`, and an `N` of
at least 2.
