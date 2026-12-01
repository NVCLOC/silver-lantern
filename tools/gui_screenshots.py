#!/usr/bin/env python3
"""Generate Silver Lantern GUI simulator screenshots using the actual renderer.

Outputs PNGs to docs/evidence/gui/ by default.  This uses simulator.render.render()
- the same renderer used by tests and the host simulator.
"""

from __future__ import annotations

import argparse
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


def open_tile(app: GuiApp, index: int) -> None:
    app.screen = "home"
    app.active_tile = None
    app.detail_key = None
    app.home_focus = index
    app.home_index = index
    app.handle_event("SET")


def open_detail(app: GuiApp, tile_index: int, item_index: int) -> None:
    open_tile(app, tile_index)
    # move to item
    screen = app.get_active_screen()
    screen.selected = 0
    screen.scroll = 0
    for _ in range(item_index):
        app.handle_event("DOWN")
    app.handle_event("SET")  # open detail


def generate(out_dir: Path) -> list[Path]:
    paths: list[Path] = []

    # Home screen
    app = GuiApp()
    paths.append(save(app, out_dir, "01_home"))

    # Home with Live View shortcut focused (unavailable)
    app = GuiApp()
    for _ in range(6):
        app.handle_event("DOWN")
    paths.append(save(app, out_dir, "02_home_live_view_focused"))

    # Live View activation attempt shows unavailable status
    app = GuiApp()
    for _ in range(6):
        app.handle_event("DOWN")
    app.handle_event("SET")
    paths.append(save(app, out_dir, "03_live_view_unavailable"))

    # Emulsion screen
    app = GuiApp()
    open_tile(app, 0)
    paths.append(save(app, out_dir, "04_emulsion"))

    # Emulsion detail - Film Grain (terminology/help/diagram)
    app = GuiApp()
    open_detail(app, 0, 1)  # Film Grain
    paths.append(save(app, out_dir, "05_emulsion_film_grain_help"))

    # Emulsion detail - Halation
    app = GuiApp()
    open_detail(app, 0, 2)  # Halation
    paths.append(save(app, out_dir, "06_emulsion_halation_help"))

    # Emulsion detail - Highlight Bloom
    app = GuiApp()
    open_detail(app, 0, 3)  # Highlight Bloom
    paths.append(save(app, out_dir, "07_emulsion_highlight_bloom_help"))

    # Emulsion detail - Push/Pull adjusted
    app = GuiApp()
    open_detail(app, 0, 4)  # Push/Pull
    app.handle_event("DOWN")  # +1 EV
    paths.append(save(app, out_dir, "08_emulsion_push_pull_adjusted"))

    # Fusion screen (gated)
    app = GuiApp()
    open_tile(app, 1)
    paths.append(save(app, out_dir, "09_fusion_gated"))

    # Fusion unavailable detail - Super Resolution
    app = GuiApp()
    open_detail(app, 1, 1)  # Super Resolution
    paths.append(save(app, out_dir, "10_fusion_super_resolution_unavailable"))

    # Fusion unavailable detail - Frame Alignment
    app = GuiApp()
    open_detail(app, 1, 2)  # Frame Alignment
    paths.append(save(app, out_dir, "11_fusion_frame_alignment_unavailable"))

    # Exposure screen
    app = GuiApp()
    open_tile(app, 2)
    paths.append(save(app, out_dir, "12_exposure"))

    # Exposure detail - EV Comp adjusted
    app = GuiApp()
    open_detail(app, 2, 0)
    app.handle_event("DOWN")  # +0.5
    app.handle_event("DOWN")  # +1.0
    paths.append(save(app, out_dir, "13_exposure_ev_comp_adjusted"))

    # Exposure detail - Zebras
    app = GuiApp()
    open_detail(app, 2, 3)  # Zebras
    paths.append(save(app, out_dir, "14_exposure_zebras_help"))

    # Low Light screen
    app = GuiApp()
    open_tile(app, 3)
    paths.append(save(app, out_dir, "15_low_light"))

    # Low Light detail - Chroma NR
    app = GuiApp()
    open_detail(app, 3, 1)  # Chroma NR
    paths.append(save(app, out_dir, "16_low_light_chroma_nr_help"))

    # Low Light detail - Multi-Frame Merge
    app = GuiApp()
    open_detail(app, 3, 3)  # Multi-Frame Merge
    paths.append(save(app, out_dir, "17_low_light_multi_frame_merge_help"))

    # Develop screen
    app = GuiApp()
    open_tile(app, 4)
    paths.append(save(app, out_dir, "18_develop"))

    # Develop detail - Tone Curve
    app = GuiApp()
    open_detail(app, 4, 3)  # Tone Curve
    paths.append(save(app, out_dir, "19_develop_tone_curve_help"))

    # Develop detail - White Balance adjusted
    app = GuiApp()
    open_detail(app, 4, 0)
    app.handle_event("DOWN")  # Cloudy
    app.handle_event("DOWN")  # Shade
    paths.append(save(app, out_dir, "20_develop_white_balance_adjusted"))

    # System screen
    app = GuiApp()
    open_tile(app, 5)
    paths.append(save(app, out_dir, "21_system"))

    # System detail - Host Only
    app = GuiApp()
    open_detail(app, 5, 4)  # Host Only
    paths.append(save(app, out_dir, "22_system_host_only_help"))

    # System detail - Live View capability unavailable
    app = GuiApp()
    open_detail(app, 5, 2)  # Live View capability
    paths.append(save(app, out_dir, "23_system_live_view_capability"))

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
