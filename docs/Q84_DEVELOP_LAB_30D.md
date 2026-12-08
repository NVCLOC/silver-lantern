# EOS 30D Develop Lab and settings

Q8.4 is an offline engineering build for the EOS 30D with Canon firmware
1.0.6. See [verification](../VERIFICATION.md) for the tested build. On the
development body, Q7c produced a JPEG from a CR2 and Q8.3b displayed the
selected RAW preview. Q8.4 still needs its own camera run.

## Controls

- From Canon MENU, press **Trash** to enter Silver Lantern. **INFO** changes
  tabs. Use the rear dial to move and **SET** to change the selected setting or
  run a develop action.
- **Emulsion** contains the film settings and **Output Size**. **Exposure**
  contains HDR, multi-exposure, and chroma noise reduction. **Develop** opens
  the Lab, develops the most recent CR2, or opens the saved viewer.
- Silver Lantern takes the whole screen: the panel's background fills the
  margins, so Canon's menu no longer shows around it.
- In **Develop Lab**, **INFO** selects stock, RGB Glitch, sync, or COLOR. The
  rear dial adjusts it. **COLOR FULL** shows the photo in full colour on
  Canon's image plane; **COLOR 16** uses the 16-colour overlay preview. **SET** develops the displayed selection after its photo
  has been painted. **MENU** cancels.
- **View Last** shows a saved JPEG preview. **MENU** goes back to Develop.
  Earlier luma-only previews remain readable. After a new menu session, the
  viewer scans previews by capture number and render slot.

The native settings use the design specification's charcoal panels, silver
labels, amber focus, row descriptions, and footer. The existing Canon overlay
has 16 palette entries. Develop Lab and the saved viewer use a palette indexed
for each photo. JPEG rendering and the creative cube use RGB independently of
the display palette.

## Custom film cube

Place a prepared Silver Lantern 8-bit **sRGB to sRGB** cube on the working CF
filesystem at `A:/SL/LOOK.SL3`. The camera module reads Silver Lantern's
binary SL3D container. Use Film Lab's `convert` command to convert a
floating-point Adobe `.cube` file, for example:

```text
python film_lab_cli.py convert my-look-65.cube LOOK.SL3
```

The binary has the ASCII magic `SL3D`, a little-endian 16-bit grid size, two
zero bytes, and exactly `size³ × 3` RGB bytes with blue varying fastest.
The module keeps the full grid and interpolates it tetrahedrally. A 65³ file
is 823,883 bytes. **CUBE** appears in Develop Lab when the file is present
and is checked when selected. The Lab applies the shown cube to the selected
CR2. Committing also selects **CUBE** for the current Emulsion settings.

Highlights and contrast adjust the base image before the cube. Grain and
noise reduction are optional settings for the final develop. The fast Lab
preview uses the CR2's embedded color data and displays the look and Glitch
controls. Grain and noise reduction are evaluated in the exported JPEG.

## Output size and timing

| Setting | Single-frame JPEG | Notes |
| --- | --- | --- |
| **Auto** | 1752 × 1167 for CUBE and every Develop Lab commit, 3504 × 2334 for other built-in-stock develops | Default |
| **Fast** | 1752 × 1167 | Combines an RGGB quad into one pixel from the lossless RAW stream |
| **Full** | 3504 × 2334 | Uses the existing full-resolution demosaic |

HDR and multiple exposure retain full resolution. The original CR2 stays
intact. Fast mode saves a separate Exif JPEG with its own dimensions.
On-camera timing depends on the image, mode, and card. The target is under
two minutes for a single-frame develop. A full-size Develop Lab commit took
190 s on the development body (card log, 2026-12-07), so Auto now develops Lab
commits at Fast size. The Develop status line shows the percentage and a
progress bar while the develop runs, and `Saving to DCIM` during the copy. [Verification](../VERIFICATION.md)
records emulator timings and the scope of the estimate.

## Offline builds

Run `OUT=/absolute/output bash payload/q7/build.sh` from the repository.
The result pairs `AUTOEXEC.BIN` with `SL/ENGINE.BIN`. The offline tests run
the ARM module against genuine 30D CR2s and execute the resident against the
pinned 1.0.6 ROM in emulation. Physical LCD palette behavior, device timing,
Canon playback of the new JPEG sizes, and the formal release gates remain
open.
