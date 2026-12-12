# Offline EOS 30D boot and Live View

This is a focused firmware emulator for the 1.0.6 startup, manual cleaning and Live View
paths. It pairs the real Silver Lantern binaries and Canon ARM code with a synthetic wind
farm scene. A pass establishes that the software can handle these inputs. The source of
the pictures is always the simulated sensor.

## Run in WSL Bash

Run from the repository root with the history needed by `payload/q7/build.sh`. Use Python
3.10+, Unicorn 2, Capstone 5, NumPy, Pillow, GNU Arm Embedded GCC and `qemu-system-arm`.
The optional window uses Tk, Pillow ImageTk and a desktop display such as WSLg.

```sh
python3 tools/eos30d/run.py
python3 tools/eos30d/run.py --interactive
```

The defaults use the following local files, which are excluded from Git. Both inputs and
the decoded main firmware are checked against pinned SHA-256 values. Use `--loader PATH`
and `--fir PATH` for other locations. To use an already extracted copy instead, pass
`--rom PATH`. This skips the package check.

| Input | Default path |
| --- | --- |
| Captured 64 KiB bootloader | `artifacts/bootloader_30d_106/30D_F87F0000_64K.bin` |
| Official 1.0.6 package | `artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir` |

The default output directory is `dist/virtual-30d/`. Change it with `--out PATH`.
Open `replay.html` locally to play or scrub the LCD frames, inspect the first sensor mosaic
and the resident menu, review each test, or see the CF lamp samples. `report.json` includes
the inputs' hashes, binary hashes and guest observations. `virtual-lv.bin` contains only the
normal run's virtual `A:/SL/LVPRB00.BIN`. No card reader, camera or network is needed.
No update program runs. Temporary binaries, RAM and firmware copies disappear on exit.

### Operate the emulator

`--interactive` runs verification first, then opens a separate QEMU session at the JUMP
menu. The controls below apply to that window only.

1. Use the rear dial counterclockwise once to focus **Live View** and press **SET**.
   The window maps the rear dial to the mouse wheel or left/right keys and SET to Enter.
   **INFO** (I) returns to the tiles. The emulator enables SET only on the Live View page.
2. Turn clockwise twice and press SET on **Live View test**. When armed, press **JUMP** (J).
3. In the simulated cleaning prompt, **Cancel** (C) calls the Canon cancel handler and
   offers the dialog again. **OK** (Enter) calls the confirm handler.
4. Use **Pause** (Space) and **Step** (Right) to inspect each scanout. QEMU pauses at the
   mailbox while waiting for input. After the one-second guest observation, the stop and
   shutdown handlers run. The window holds the last frame and offers **Restart** from the
   startup snapshot. Escape closes the VM.

Neither the interactive pace nor the looping HTML replay measures camera frame rate.

## What runs

| Phase | Executed code | Simulated or omitted |
| --- | --- | --- |
| Package | Captured stage 2 checks and decodes the FIR in Unicorn. The host reads its item directory and verifies MAIN_FIRMWARE. | The package is supplied as a file. Execution stops before its updater. |
| Reset and card | ARM946 Unicorn starts at `0xFFFF0000`. Stage 1 copies stage 2. Modes 1 and 6 run Canon card detection, FAT lookup and AUTOEXEC loading from a RAM-only 64 MiB FAT16 card. | Session flags, CF controller reads and DMA completion, TCM, pin setup and UART. Write hooks reject unexpected card and flash writes. |
| Startup | The bytes loaded at `0x800000` enter the startup fixture. It runs relocation, the modified usrInit, usrRoot and Startup through task creation. | A new CPU context at the loader boundary, driver and library initialization, scheduler, task creation tail. |
| Resident and GUI | The first 1.5 MiB of startup RAM is handed to an ARM926 QEMU machine. Real resident steps load the card's ENGINE, process menu inputs and render the overlay. | Section aliases, per-task stacks, cooperative task switches, window services, allocator and runtime file I/O. The SL file is read from the same FAT chains. Probe bytes go to an in-memory file sink. |
| Cleaning | Canon menu callback checks properties, creates a dialog, handles Cancel/OK and sends GUI mode requests to MainCtrl. The ROM sets and clears the lock. | Property replies, event delivery, dialog presentation and MPU responses. The virtual mirror follows the observed commands. |
| Readout | MainCtrl dispatches the start and stop acts. LiveviewImage, the image pass, interrupt callbacks, RawToVram task and LCD plane selection execute in the private ROM copy. | A 704 × 240 8-bit RGGB input and guest demosaic/colour conversion replace sensor and DIGIC work. Timing, cache, defect scan, shared memory and display services are modeled. |
| Shutdown | Canon stop, end task, shutdown notification and the defect task's unlock path execute. | Mechanical motion, power rails, actual defect measurements and thermal behavior. |

`tools/eos30d/machine.c` lists the service hooks. The 64 MiB QEMU bus includes the
camera RAM model, ROM, synthetic input and output storage. Its size says nothing about
physical RAM. The signed-chroma 4:1:1 packing follows the project's playback approximation.
The actual sensor data format, power and timing during cleaning remain unknown. This model
does not run every VxWorks task, firmware update, shooting mode, lens or peripheral.

## Reading the checks

- A damaged FIR and an unmarked card must be rejected. A missing boot marker goes to the
  stock entry. Two refused property combinations and Cancel must keep the mirror down.
- The positive run expects 24 distinct LCD frames and checks the two saved planes byte
  for byte against the first two display commits. A black input must fail the motion test
  even though the slot addresses alternate.
- Lock loss, a read error, half-press, MENU, PLAY, a frozen slot, an invalid address,
  deferred start, power loss and an existing readout exercise refusal or cleanup.
  A separate control exercises the old IFControl race and ends at its reproduction.
- The second boot uses the current `SL_LV_DIAG=1` resident with the same module. The test
  samples bit 1 of the virtual CF GPIO every 100 guest milliseconds, over a full cycle
  per gate. One pulse means capture busy, two mean card lock refused, three mean module
  load failed and four mean the module ran. Four pulses alone cannot establish frame
  delivery. The normal build must leave the diagnostic lamp off.

See [the probe format](LIVE_VIEW_PLAN_30D.md), [the address trace](../RESEARCH.md) and
[the test record](../VERIFICATION.md). Physical Live View remains unverified.
