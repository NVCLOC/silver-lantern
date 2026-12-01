#!/usr/bin/env python3
"""Generate Silver Lantern GUI simulator screenshots using the actual renderer.

Outputs PNGs to docs/evidence/gui/ by default.  This uses simulator.render.render()
- the same renderer used by tests and the host simulator.
"""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from simulator import GuiApp, render  # noqa: E402


def save(app: GuiApp, out_dir: Path, name: str) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    path = out_dir / f"{name}.png"
    render(app).save(path)
    print(path)
    return path


def generate(out_dir: Path) -> list[Path]:
    paths: list[Path] = []

    # Home screen
    app = GuiApp()
    paths.append(save(app, out_dir, "01_home"))

    # Home with Live View shortcut focused (unavailable)
    app = GuiApp()
    for _ in range(6):  # move to LV shortcut (after 6 tiles)
        app.handle_event("DOWN")
    paths.append(save(app, out_dir, "02_home_live_view_focused"))

    # Emulsion
    app = GuiApp()
    app.handle_event("SET")  # open Emulsion (first tile)
    paths.append(save(app, out_dir, "03_emulsion"))

    # Emulsion with changed setting
    app = GuiApp()
    app.handle_event("SET")
    app.handle_event("SET")  # profile cycles
    app.handle_event("DOWN")
    app.handle_event("SET")  # grain cycles
    paths.append(save(app, out_dir, "04_emulsion_changed"))

    # Fusion (capability-gated)
    app = GuiApp()
    app.home_focus = 1
    app.home_index = 1
    app.handle_event("SET")
    paths.append(save(app, out_dir, "05_fusion_gated"))

    # Exposure
    app = GuiApp()
    app.home_focus = 2
    app.home_index = 2
    app.handle_event("SET")
    paths.append(save(app, out_dir, "06_exposure"))

    # Low Light
    app = GuiApp()
    app.home_focus = 3
    app.home_index = 3
    app.handle_event("SET")
    paths.append(save(app, out_dir, "07_low_light"))

    # Develop
    app = GuiApp()
    app.home_focus = 4
    app.home_index = 4
    app.handle_event("SET")
    paths.append(save(app, out_dir, "08_develop"))

    # System
    app = GuiApp()
    app.home_focus = 5
    app.home_index = 5
    app.handle_event("SET")
    paths.append(save(app, out_dir, "09_system"))

    # Live View activation attempt shows unavailable status
    app = GuiApp()
    app.home_focus = 6
    app.handle_event("SET")  # activate_live_view() -> unavailable
    paths.append(save(app, out_dir, "10_live_view_unavailable"))

    return paths


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out-dir", default=str(ROOT / "docs" / "evidence" / "gui"))
    args = parser.parse_args()
    paths = generate(Path(args.out_dir))
    print(f"generated {len(paths)} screenshots")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
