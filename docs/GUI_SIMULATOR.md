# Silver Lantern GUI Simulator (Host)

**Status:** `[SRC]` `[HOST]` (portable host simulator only; no camera execution claim)  
**Branch/worktree:** `gui/polish` (based on `gui/simulator` 2cc7aa2)  
**Date:** 2026-11-30

## Purpose

Polished, isolated, portable host-side simulator for Silver Lantern's graphical
interface, targeting the Canon EOS 30D product direction. It is not a camera
payload, not a flasher GUI patch, and not evidence of on-camera behavior.

## Display and aesthetic

- Logical display: **320x240** RGB.
- Palette: charcoal backgrounds, silver typography, amber highlights.
- Style: compact photographic-instrument aesthetic.
- Rendering: programmatic Pillow drawing only; no AI-generated graphical assets,
  no external font files, no Canon firmware assets. Text uses a built-in 5x7
  bitmap font; icons are original 24x24 1-bit bitmaps in `simulator/icons.py`.

## Main tiles

Home screen has six main tiles with original bitmap icons and concise descriptions:

| Tile | Icon concept | Purpose | Capability notes |
|---|---|---|---|
| Emulsion | Film strip | Film looks & grain | Profiles grounded in `engine/profiles/*.film` names |
| Fusion | Layered photos | Multi-frame merge | **Gated**: planned objective, not implemented |
| Exposure | Aperture | Tone and metering | Host simulator settings only |
| Low Light | Moon and stars | Noise and merge | Host simulator settings only |
| Develop | Adjustment sliders | Color and tone | Host simulator settings only |
| System | Gear | Status and info | Reports Live View/Fusion unavailable; host-only |

## Navigation

Logical input events (AGENTS.md model): **UP/DOWN** are logical navigation
events mapped from physical controls, not physical buttons.

- **UP/DOWN**: move focus/selection; adjust value in detail view.
- **SET**: open tile, open setting detail/help, cycle/toggle in detail, or
  activate Live View shortcut.
- **BACK**: return from detail to tile, or tile to home.

## Contextual help

Every adjustable setting has contextual help accessible through existing logical
controls. Press `SET` on a setting row to open a detail/help screen showing:
what the feature does, when to use it, what it affects, tradeoffs, and why
unavailable when applicable. Detail view allows UP/DOWN adjustment and SET
cycling.

Required terminology preserved: **Halation**, **Multi-Frame Merge**,
**Super Resolution**, **Zebras**, **Film Grain**, **Push/Pull**,
**Frame Alignment**, **Chroma NR**, **Highlight Bloom**.

## Educational diagrams

Deterministic programmatic diagrams appear in detail screens where helpful:
Film Grain comparison, Halation glow, Highlight Bloom spread, Multi-Frame Merge,
Zebras clipping warning, EV Comp, Tone Curve, Frame Alignment, and
Super Resolution. Diagrams are explanatory only; they never simulate genuine
sensor Live View or misrepresent unavailable capabilities.

## Live View and capability gating

Bottom Live View shortcut is always visible and remains **visibly unavailable**
until genuine sensor Live View is supported. Activating it reports:
`Unavailable until genuine sensor Live View is supported`.

Fusion controls are capability-gated: unavailable, red-styled, and cannot be
activated/adjusted. Unavailable capabilities are reported as unavailable; no
simulated sensor data.

## Host-only identification

Settings are host-simulator state unless proven otherwise. Detail screens show
`HOST-ONLY` badges and System includes a "Host Only: Simulator" status item to
avoid implying camera functionality.

## Stock-menu coexistence (host emulation)

`gui/sl_gui_coexist.c` models a single display owner between a stand-in stock Canon
menu/shooting state and the Silver Lantern menu: entry from the stock menu, exit
back to the stock cursor, stock priority for MENU and shutter, refusal while an
exposure is in progress, and display release on a guest fault. It is a host-only
arbitration model, not evidence of on-camera coexistence. See
`docs/GUI_COEXISTENCE.md`.

## Files

- `simulator/model.py` - deterministic GUI state machine, help content, logical events.
- `simulator/render.py` - 320x240 renderer (Pillow, programmatic).
- `simulator/icons.py` - original 24x24 bitmap icon library.
- `simulator/__init__.py` - package exports.
- `tools/gui_screenshots.py` - generates screenshots using actual renderer.
- `simulator/tests/test_gui.py` - deterministic tests.
- `gui/sl_gui_coexist.h`, `gui/sl_gui_coexist.c` - portable C stock/SL coexistence
  arbitration model; tests in `gui/test_gui_coexist.c`, controls in `gui/controls.sh`.
- `docs/evidence/gui/*.png` - screenshots generated from actual renderer.
- `docs/GUI_DESIGN_SPEC.md` - design spec and native-port considerations.

## Run

From the worktree root:

```powershell
python -m pytest simulator/tests -q
python tools/gui_screenshots.py
```

## Verification

Run:

- `python -m pytest simulator/tests -q` — all tests pass (counts change as tests are added).
- `python tools/gui_screenshots.py` — **23 screenshots generated** using the
  actual implemented renderer.

Coverage includes navigation, detail/help access, both-direction adjustment,
terminology preservation, help content presence, capability gating, unavailable
activation prevention, host-only identification, rendering bounds, long text
clamping/wrapping, deterministic output, and screenshot generation.

## Safety / scope

- No camera payloads modified.
- No physical hardware capabilities invented.
- No AI-generated graphical assets.
- No hardware deployment.
- No subagents.
