# Q8.3b Develop Lab qualification on the EOS 30D

Use a spare qualification CF card with the verified Q8.3b RAM-only pair and the
EOS 30D 1.0.6 body already configured for the previous Q7c card. The local source
image is `Q83b_lab_fat16.img` (64 MiB, superseding `Q83_lab_fat16.img`, which
showed a white photo area due to `dev_prog` repaint starvation; see `RESEARCH.md`
§4ak and `RISK_REGISTER.md` R-88). Check it against `Q83b_lab_SHA256SUMS`.
The image itself contains no photos. Use copies of EOS 30D images on the spare
card. This test has no firmware update, bootflag change or live write to firmware.

## Prepare the card and camera

1. Keep a backup of the spare card and the files used for the test. Power on with
   the Q8.3b pair and verify that Canon starts normally. Set **Auto power off** to
   **Off** or **8 min**. Keep a charged battery in the camera.
2. In one Canon folder, record a JPEG-only test shot and then three RAW+JPEG
   shots (or copy the preserved baseline RAW+JPEG pairs onto the freshly flashed
   card). For the last three use a portrait, a daylight scene with strong colors
   and a dark scene with a bright sign or point light. Keep Canon's file
   numbering mode and folder constant. Write down the highest capture number.
3. Take a baseline copy of the folder and hash the original CR2s and JPEGs.
   Use the Adobe RGB or sRGB Canon setting already in use. The lab resolves
   the family by the four-digit number and folder.
   *(Optional orphan-recovery check: if an empty `A:/SL/Snnnn_00.JPG` from an
   earlier interrupted run is left in `A:/SL/`, confirm the new develop skips it
   and writes `Snnnn_01.JPG` without deleting originals.)*

## Check preview, selection and cancellation

4. Press **PLAY**. On the rear Quick Control Dial select the **middle** of the
   three RAW+JPEG photos, so the newest-file fallback would pick a different
   shot. Press **MENU** to open Canon's menu, then **Trash** to open Silver Lantern.
   Press **INFO** until **DEV** is active. Dial to **DEVELOP LAB** and press **SET**.
   It should show the actual 288×170 preview image (not a white panel), with the
   selected file's folder and number on the narrow non-overlapping control strip
   under the photo. A **NEWEST** label, the wrong photo, a white area, or
   `PREVIEW DISPLAY FAILED` (`0x113`, which blocks `SET` and leaves Canon's
   palette untouched) fails this check.
5. Record the first value on the **MS** line. With the rear dial, step through
   the 14 stock choices and record typical and slowest values on the right side
   of **MS**. Check **STD**, **GOLD** and **SUPERIA** on the same scene and confirm
   each renders promptly with distinct color. Press **INFO** once to highlight the
   Glitch field (confirm the strip updates immediately without needing a dial
   click). Cycle **OFF → BRIDGE → CROSS → STUCK** with **SYNC 0**.
   Confirm the color changes without moving image features. Press **INFO** again,
   then dial **SYNC 2** and confirm both color changes and displaced horizontal
   bands. Press **INFO** to return to the stock field.
   *(Guard check: press **SET** immediately after a rapid dial click while the
   preview is still updating — **SET** must not start a develop until the current
   selection is painted.)*
6. Press **MENU** during preview. Press **PLAY** and check whether the camera
   returns to the same photo with normal palette and controls. Repeat with the
   JPEG-only frame. The Lab should show **NO RAW** with its folder/file number and
   create no output. Return to the original test frame.

## Check commit, Canon playback and numbering

7. Reopen Develop Lab from that RAW+JPEG frame. Set **STD**, **CROSS**, **SYNC 2**.
   Wait until the selected effect appears, then press **SET**. Let the job cross
   a minute boundary. Record the elapsed time, DEV result and the reported
   **OUT:Snnnn-kk DCIM:ddd-mmmm**. A minute-rollover cancel fails the Q7c guard
   check. Give the CF lamp time to go dark before moving the power switch.
8. Press **PLAY** and look for the newly reported DCIM number. Check single-image
   display, magnified view and the nine-image index thumbnail. If the export is
   absent, power off normally, power back on and repeat. Record the first point
   at which Canon discovers and opens it. Compare the color corruption and tear
   bands against the preview. On a portrait source, also record the playback
   rotation and check the JPEG Exif Orientation on a computer.
9. Take one normal Canon shot. In the same numbering mode and folder it should
   follow the previous highest Canon capture number. Compare the original
   CR2s and JPEGs against their baseline hashes. Compare the DCIM export with
   the staged A:/SL JPEG. A matching file on a computer verifies integrity.
   Only successful display and zoom on the 30D verify Canon playback.
10. Run a second develop and cancel with **MENU** while the row count advances.
    Check that the partial job has no new DCIM JPEG. Use **PLAY** to confirm
    Canon's UI and palette are back. The lab's full-card, collision, cancel
    during copy and lost-session paths have offline tests. The last can leave
    a partial DCIM file, even though the A:/SL file is complete.

## Additional image checks

- On the point-light RAW, compare **STD** and **CINE800T** with Glitch off. Look
  for red halos around bright edges and record differences between the LCD and
  full JPEG. This preset currently uses the existing highlight-driven halation
  and bloom pass. Report which neon colors produce a visible halo.
- In **FILM**, change **GRAIN**, **HILIGHT** and **CONTR** one at a time and compare
  finished JPEGs. Grain is visible in the full develop. The Lab preview omits it.
  **KEEP CR2** is locked on.
- In **EXP**, use **DEVELOP LATEST** after a tripod-mounted 3-shot AEB bracket and
  test matching **HDR 3F 1EV** or **3F 2EV**. Compare it with the middle exposure.
  For multi-exposure, shoot 2–4 frames, disable HDR, and test the matching
  **MULTI-EXP** count with **ADD**, **AVG**, **LIGHTEN** and **DARKEN**. The Lab
  commits a single frame.
- For **NR**, render the same high-ISO RAW via **DEVELOP LATEST** with **OFF** and
  **HIGH**, and inspect shadow noise and fine detail at 100%. Keep the files for
  a controlled comparison.
- **VIEW LAST** should show the latest staged output as a luma preview. The
  Develop Lab's preview is the place to judge color before saving.

Record the firmware revision, lens, ISO, settings, file numbers, timings,
preview photos and any error code. Physical color, resource use, DCIM indexing
and capture numbering remain to be qualified (R-87–R-95).
