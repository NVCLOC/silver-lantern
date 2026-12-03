# Silver Lantern offline camera interface

The simulator opens on Canon's simulated shooting screen. Press **JUMP** to open Silver Lantern, turn the **rear Quick Control Dial** to select a tile, and press **SET**. Each page has a **Back to tiles** entry. Turning the dial backward from the first setting reaches it immediately.

## Run from the worktree

Use WSL Bash with a C99 compiler, Make, Python 3, Pillow and Tk with ImageTk. The graphical window requires a display such as WSLg. The scripted simulator and pixel tests run headless.

```sh
make -C gui/offline simulator
```

| Camera control | Simulator key | Behavior |
|---|---|---|
| JUMP | J | Open from eligible shooting idle or close the guest. Canon keeps playback JUMP. |
| Rear Quick Control Dial | [ and ] | Move focus or turn a draft value in either direction. |
| SET | Enter | Open a page, read help, save a draft, acknowledge a message or cancel a running test. |
| MENU / Playback | M / P | Return the display to Canon and operate the stock screen. |
| Main Dial | comma / period | Both directions go to stock. |
| Half-press / release / full shutter | H / R / Space | Simulate focus, release or capture. Exposure and card writing advance on stock timer ticks. |

Emulsion, Exposure, Low Light and Develop keep editable recipe values in session memory. **SET** commits an edit. JUMP or display revocation discards the pending edit. Unavailable rows still open their help and explain the missing capability. Fusion capture, multi-frame merge, Canon exposure/metering changes, Zebras and sensor Live View stay gated. System reports the host build, display and capabilities.

**Develop → Test tone strip** applies the saved Contrast to a synthetic 16-step grayscale reference. The result shows how that one setting shifts tones around middle gray. Clear **Tone-strip reference loaded** before running the test to see the error. Restore it and run again to recover. The interactive simulator's 350 ms ticks make the transition visible. They are illustrative timing.

For a scripted run, commands are applied one at a time. Each `tick` advances a stock exposure/write or up to four work samples. The following saves an in-progress image:

```sh
make -C gui/offline
python3 gui/offline/camera_sim.py --events jump cw cw cw cw set cw cw cw cw set tick --png /tmp/strip.png
make -C gui/offline test controls
python3 gui/offline/test_simulator.py --library "$PWD/gui/offline/build/libslui.so" --window
```

The committed native-size PNGs serve as rendering baselines. Use `make -C gui/offline screenshots` to regenerate them when intentionally updating the visual design. [Screenshot directory](../../docs/evidence/r78_offline_ui/)

## Component boundary

The C API in **ui.h** takes a window ticket, physical navigation notifications, idle work steps and a packed-row sink. The host adapter delivers every physical command to its stock handler exactly once, samples the resulting state, then lets the guest observe eligible controls. Its demo display grant represents a full 320 × 240 guest window. Real R-78 still provides the minimal status panel.

A future adapter must supply a fresh nonzero ticket for each grant, call `ui_window(ui, 0)` on loss, and serialize UI callbacks. Compositor exposes request a full redraw. The sink checks ownership, ticket, allowed geometry and capture eligibility inside its drawing context before accepting each row. Failed submissions retain the damaged rows for retry. The simulated host uses the project's single display authority and a private framebuffer. The portable component has no heap, framebuffer pointer, stock-command return value, camera filesystem, or palette programming.

The renderer reuses the six original tile icons, bitmap alphabet and immutable settings catalog. It emits low-nibble-even packed pixels, caches each visible setting's presentation for its scanlines, skips clean frames and limits redraws to changed row bands. `Ui` is 64 bytes and the caller lends one 160-byte scratch row. The simulation maps palette roles to RGB for its PNG and window outputs.

With ARM GCC 13.2.1 at `-Os`, the largest static stack frame is 128 bytes. The unlinked model and renderer objects report 18,209 bytes of code and read-only data combined, with zero .data and .bss. Stack figures are per function. The existing native image has 1,384 bytes of spare reserve. Later integration needs a separate placement budget, proven full-window geometry and stock palette mapping, and evidence that navigation alongside stock dispatch preserves shooting behavior. Qualification here is **[SRC] [HOST]**. [R-78 architecture and qualification](../../docs/R78_COEXISTENCE_30D.md)
