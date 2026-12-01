# Silver Lantern GUI Simulator (Host)

**Status:** `[SRC]` `[HOST]` (portable host simulator only; no camera execution claim)  
**Branch/worktree:** `gui/simulator`  
**Date:** 2026-11-30

## Purpose

This adds an isolated, portable host-side simulator for Silver Lantern's original
graphical interface, targeting the Canon EOS 30D product direction. It is not a
camera payload, not a flasher GUI patch, and not evidence of on-camera behavior.

## Display and aesthetic

- Logical display: **320x240** RGB.
- Palette: charcoal backgrounds, silver typography, amber highlights.
- Style: compact photographic-instrument aesthetic.
- Rendering: programmatic Pillow drawing only; no AI-generated graphical assets,
  no external font files, no Canon firmware assets. Text uses a small built-in
  5x7 bitmap font defined in code for deterministic output.

## Main tiles

The home screen has six main tiles:

| Tile | Purpose | Capability notes |
|---|---|---|
| Emulsion | Film simulation profile and look controls | Profiles grounded in `engine/profiles/*.film` names |
| Fusion | Multi-frame fusion modes | **Capability-gated**: Fusion is a planned objective, not implemented |
| Exposure | Exposure/tone display controls | Host simulator settings only; no physical hardware control claims |
| Low Light | NR and multi-frame merge controls | Grounded in engine scope; camera acquisition not claimed |
| Develop | Development adjustments | Host simulator settings only |
| System | Version and capability status | Reports Live View/Fusion unavailable |

## Navigation

Logical input events (AGENTS.md model): **UP/DOWN** are logical navigation events
mapped from physical controls, not physical buttons.

- **Dial / UP-DOWN**: move focus/selection.
- **SET**: open tile, activate selected setting, or activate Live View shortcut.
- **BACK**: return from a tile settings screen to home.

The home focus includes the six tiles and the bottom Live View shortcut.

## Live View shortcut

A bottom Live View shortcut is always visible. Genuine sensor Live View is not
supported for the EOS 30D, so the shortcut remains **visibly unavailable**:

- dimmed styling when unfocused,
- amber focus outline when selected,
- label reads `Live View unavailable`,
- activation reports: `Unavailable until genuine sensor Live View is supported`,
- no simulated Live View, no sensor readout, no fake preview.

## Capability-gated controls

Unavailable capabilities are reported as unavailable and cannot be silently
simulated. Fusion controls (`Mode`, `Alignment`, `Frames`) are capability-gated:
they display `Unavailable`, include an explicit unavailable reason, and ignore
activation/adjustment while the capability is false.

## Platform Contract v0.2 alignment

Reviewed: `docs/handover/PLATFORM_CONTRACT_V2.md` (proposal, not implemented API).

Aligned where practical:

- Logical input events are used (UP/DOWN/SET/BACK); UP/DOWN are logical, not
  physical buttons.
- Unavailable features are reported unavailable; no simulated Live View/sensor data.
- 320x240 preview/display target matches the contract's preview target.
- Capability state is explicit (`live_view`, `fusion`).

Incompatibilities / non-implementation (documented, out of scope to change here):

- This simulator does not implement the proposed v0.2 C ABI (`platform_*`,
  `SlFrame`, `SlCapabilitySet`, `SlConfig`, arena/file APIs). It is a Python host
  simulator for GUI behavior and rendering.
- It does not provide `platform_poll_input_event`, file I/O, persistence,
  display adapter negotiation, or camera frame acquisition.
- It does not modify `docs/PLATFORM_CONTRACT.md`, shared platform code, or the
  photography engine worktree.

## Files

- `simulator/model.py` - deterministic GUI state machine and logical events.
- `simulator/render.py` - actual 320x240 renderer (Pillow, programmatic).
- `simulator/__init__.py` - package exports.
- `tools/gui_screenshots.py` - generates screenshots using `simulator.render`.
- `simulator/tests/test_gui.py` - deterministic tests.
- `docs/evidence/gui/*.png` - screenshots generated from the actual renderer.

## Run

From the worktree root:

```powershell
python -m pytest simulator/tests -q
python tools/gui_screenshots.py
```

## Verification

Executed in this worktree on 2026-11-30:

- `python -m pytest simulator/tests -q` — **34 passed**.
- `python tools/gui_screenshots.py` — **10 screenshots generated** using the
  actual implemented renderer.

Test coverage includes:

- Navigation: dial UP/DOWN wrap, SET open, BACK return, all six tiles open.
- Settings changes: choice cycling, toggle, persistence after back.
- Rendering boundaries: 320x240 size, RGB mode, long text clamping, all screens
  render without exceptions.
- Unavailable capabilities: Live View shortcut unavailable and visible, Fusion
  controls gated and unchangeable, system capability status.

## Safety / scope

- No camera payloads modified.
- No physical hardware capabilities invented.
- No AI-generated graphical assets.
- No hardware deployment.
- No subagents.