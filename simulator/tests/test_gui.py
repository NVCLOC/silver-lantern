"""Deterministic tests for the Silver Lantern 320x240 GUI simulator.

Covers navigation, settings changes, rendering boundaries, and unavailable
capabilities.  Rendering tests exercise the actual implemented renderer.
"""

from __future__ import annotations

from collections import Counter
from pathlib import Path

import pytest

from simulator import (
    BACK,
    DOWN,
    RENDER_HEIGHT,
    RENDER_WIDTH,
    SET,
    UP,
    GuiApp,
    Screen,
    render,
)
from simulator.model import CAP_FUSION, CAP_LIVE_VIEW, ItemKind
from simulator.render import AMBER, CHARCOAL, CHARCOAL_2, RED_DIM, SILVER, SILVER_DIM


# --- helpers ---

def open_tile(app: GuiApp, index: int) -> None:
    app.screen = Screen.HOME
    app.active_tile = None
    app.home_focus = index
    app.home_index = index
    app.handle_event(SET)


def colors(img):
    return set(img.get_flattened_data())


def color_counts(img):
    return Counter(img.get_flattened_data())


# --- navigation ---

def test_home_starts_at_first_tile():
    app = GuiApp()
    assert app.screen == Screen.HOME
    assert app.home_index == 0
    assert app.home_focus == 0
    assert not app.is_live_view_focused()


def test_dial_down_moves_through_tiles_and_live_view():
    app = GuiApp()
    labels = []
    for _ in range(7):  # 6 tiles + LV shortcut
        app.handle_event(DOWN)
        labels.append(app.status)
    assert labels == [
        "Fusion",
        "Exposure",
        "Low Light",
        "Develop",
        "System",
        "Live View unavailable",
        "Emulsion",
    ]


def test_dial_up_wraps_from_home_top_to_live_view():
    app = GuiApp()
    app.handle_event(UP)
    assert app.is_live_view_focused()
    assert app.status == "Live View unavailable"


def test_set_opens_tile_and_back_returns_home():
    app = GuiApp()
    app.handle_event(SET)
    assert app.screen == Screen.TILE
    assert app.active_tile == "emulsion"
    app.handle_event(BACK)
    assert app.screen == Screen.HOME
    assert app.active_tile is None


def test_back_on_home_is_safe():
    app = GuiApp()
    status = app.handle_event(BACK)
    assert app.screen == Screen.HOME
    assert status == "Home"


def test_tile_navigation_wraps():
    app = GuiApp()
    open_tile(app, 0)  # Emulsion has 4 items
    screen = app.get_active_screen()
    assert screen.selected == 0
    app.handle_event(UP)
    assert screen.selected == 3
    app.handle_event(DOWN)
    assert screen.selected == 0


def test_all_six_tiles_open():
    app = GuiApp()
    names = []
    for i, tile in enumerate(app.tiles):
        open_tile(app, i)
        assert app.screen == Screen.TILE
        assert app.active_tile == tile.id
        names.append(app.get_active_screen().title)
        app.handle_event(BACK)
    assert names == ["Emulsion", "Fusion", "Exposure", "Low Light", "Develop", "System"]


def test_unknown_event_ignored():
    app = GuiApp()
    before = app.snapshot()
    status = app.handle_event("LEFT")
    after = app.snapshot()
    assert status == "Ignored: LEFT"
    assert before["screen"] == after["screen"]
    assert before["home_focus"] == after["home_focus"]
    assert before["active_tile"] == after["active_tile"]


# --- settings changes ---

def test_emulsion_profile_cycles_on_set():
    app = GuiApp()
    open_tile(app, 0)
    item = app.get_setting("emulsion", "profile")
    assert item.value == "Provia 100F"
    app.handle_event(SET)
    assert item.value == "Velvia 50"
    app.handle_event(SET)
    assert item.value == "Portra 160"


def test_emulsion_profile_wraps():
    app = GuiApp()
    item = app.get_setting("emulsion", "profile")
    for _ in range(len(item.options)):
        item.activate(app)
    assert item.value == "Provia 100F"


def test_toggle_setting_changes():
    app = GuiApp()
    open_tile(app, 0)
    # move to Halation (index 2)
    app.handle_event(DOWN)
    app.handle_event(DOWN)
    item = app.get_setting("emulsion", "halation")
    assert item.kind == ItemKind.TOGGLE
    assert item.value is False
    app.handle_event(SET)
    assert item.value is True
    app.handle_event(SET)
    assert item.value is False


def test_choice_setting_changes_and_is_reported():
    app = GuiApp()
    open_tile(app, 3)  # Low Light
    app.handle_event(SET)  # NR Strength cycles
    item = app.get_setting("low_light", "nr_strength")
    assert item.value == "High"  # Medium -> High
    assert "NR Strength" in app.status


def test_settings_change_persists_after_back():
    app = GuiApp()
    open_tile(app, 0)
    app.handle_event(SET)  # profile -> Velvia 50
    app.handle_event(BACK)
    assert app.get_setting("emulsion", "profile").value == "Velvia 50"
    open_tile(app, 0)
    assert app.get_setting("emulsion", "profile").value == "Velvia 50"


def test_develop_settings_functional():
    app = GuiApp()
    open_tile(app, 4)
    wb = app.get_setting("develop", "white_balance")
    assert wb.value == "Daylight"
    app.handle_event(SET)
    assert wb.value == "Cloudy"
    app.handle_event(DOWN)
    app.handle_event(SET)
    contrast = app.get_setting("develop", "contrast")
    # "0" at index 2 in ["-2","-1","0","+1","+2"] cycles to "+1"
    assert contrast.value == "+1"


def test_exposure_settings_functional():
    app = GuiApp()
    open_tile(app, 2)
    ev = app.get_setting("exposure", "ev_comp")
    assert ev.value == "0.0"
    app.handle_event(SET)
    assert ev.value == "+0.5"


# --- capability-gated controls ---

def test_live_view_capability_unavailable_by_default():
    app = GuiApp()
    assert app.live_view.supported is False
    assert app.capabilities[CAP_LIVE_VIEW] is False


def test_live_view_shortcut_activation_reports_unavailable():
    app = GuiApp()
    app.home_focus = 6
    status = app.handle_event(SET)
    assert status == "Unavailable until genuine sensor Live View is supported"
    assert app.screen == Screen.HOME  # does not navigate away


def test_live_view_shortcut_visible_in_footer_when_focused():
    app = GuiApp()
    for _ in range(6):
        app.handle_event(DOWN)
    assert app.is_live_view_focused()
    img = render(app)
    assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)
    # amber outline/focus should be present
    assert AMBER in colors(img)
    # "Live View unavailable" is drawn in silver/silver_dim; footer exists
    footer_region = img.crop((0, RENDER_HEIGHT - 30, RENDER_WIDTH, RENDER_HEIGHT))
    assert CHARCOAL_2 in colors(footer_region)


def test_fusion_controls_are_gated():
    app = GuiApp()
    assert app.capabilities[CAP_FUSION] is False
    for key in ("fusion_mode", "alignment", "capture_count"):
        item = app.get_setting("fusion", key)
        assert not item.is_available(app)
        assert item.display_value(app) == "Unavailable"
        msg = item.activate(app)
        assert "unavailable" in msg.lower()
        # value must not change
        before = item.value
        item.adjust(app, 1)
        assert item.value == before


def test_fusion_gated_setting_does_not_change_on_set_in_ui():
    app = GuiApp()
    open_tile(app, 1)  # Fusion
    item = app.get_setting("fusion", "fusion_mode")
    before = item.value
    app.handle_event(SET)  # tries to activate gated item
    assert item.value == before
    assert "unavailable" in app.status.lower()


def test_system_reports_capabilities_unavailable():
    app = GuiApp()
    assert app.get_setting("system", "live_view_cap").value == "Unavailable"
    assert app.get_setting("system", "fusion_cap").value == "Unavailable"


# --- rendering boundaries and properties ---

def test_render_dimensions():
    app = GuiApp()
    img = render(app)
    assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)


def test_all_home_and_tile_screens_render_within_bounds():
    app = GuiApp()
    screens = [render(app)]
    for i in range(len(app.tiles)):
        a = GuiApp()
        open_tile(a, i)
        screens.append(render(a))
    for img in screens:
        assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)
        # ensure no transparent/invalid mode issues; RGB only
        assert img.mode == "RGB"
        # all pixels should be within image bounds by construction
        w, h = img.size
        assert w == 320 and h == 240


def test_render_uses_expected_palette_colors():
    app = GuiApp()
    img = render(app)
    c = colors(img)
    assert CHARCOAL in c
    assert AMBER in c
    assert SILVER in c or SILVER_DIM in c


def test_home_selection_state_visible():
    app = GuiApp()
    img0 = render(app)
    app.handle_event(DOWN)
    img1 = render(app)
    # Different selection should change the image
    assert list(img0.get_flattened_data()) != list(img1.get_flattened_data())
    assert AMBER in colors(img1)


def test_tile_selection_state_visible():
    app = GuiApp()
    open_tile(app, 0)
    img0 = render(app)
    app.handle_event(DOWN)
    img1 = render(app)
    assert list(img0.get_flattened_data()) != list(img1.get_flattened_data())


def test_live_view_footer_always_present():
    app = GuiApp()
    imgs = [render(app)]
    for i in range(len(app.tiles)):
        a = GuiApp()
        open_tile(a, i)
        imgs.append(render(a))
    for img in imgs:
        footer = img.crop((0, RENDER_HEIGHT - 30, RENDER_WIDTH, RENDER_HEIGHT))
        fc = colors(footer)
        # footer background line/fill present
        assert CHARCOAL_2 in fc or CHARCOAL in fc
        # LV badge/text uses silver/amber tones in the footer
        assert SILVER_DIM in fc or SILVER in fc or AMBER in fc


def test_live_view_unavailable_has_dim_styling_when_not_focused():
    app = GuiApp()
    img = render(app)
    # bottom-left LV area should not be amber-highlighted box when unfocused+unavailable
    lv_box = img.crop((8, RENDER_HEIGHT - 24, 35, RENDER_HEIGHT - 6))
    box_colors = colors(lv_box)
    # unavailable unfocused: outline is CHARCOAL_3, not amber
    assert AMBER not in box_colors


def test_live_view_focused_has_amber_outline():
    app = GuiApp()
    app.home_focus = 6
    img = render(app)
    lv_area = img.crop((6, RENDER_HEIGHT - 26, 37, RENDER_HEIGHT - 4))
    assert AMBER in colors(lv_area)


def test_rendering_boundaries_long_text_clamped():
    # Render should not raise or write out of bounds even with long status/text.
    app = GuiApp()
    app.status = "X" * 500
    img = render(app)
    assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)

    app2 = GuiApp()
    open_tile(app2, 0)
    screen = app2.get_active_screen()
    screen.items[0].description = "Y" * 500
    screen.items[0].label = "L" * 200
    img2 = render(app2)
    assert img2.size == (RENDER_WIDTH, RENDER_HEIGHT)


def test_render_all_tiles_no_exceptions():
    app = GuiApp()
    for i in range(len(app.tiles)):
        a = GuiApp()
        open_tile(a, i)
        # navigate through all items
        screen = a.get_active_screen()
        for _ in range(len(screen.items) + 2):
            a.handle_event(DOWN)
            img = render(a)
            assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)


def test_gated_item_renders_red_unavailable():
    app = GuiApp()
    open_tile(app, 1)  # Fusion
    img = render(app)
    assert RED_DIM in colors(img)


def test_deterministic_render_same_state_same_bytes():
    app = GuiApp()
    b1 = render(app).tobytes()
    b2 = render(app).tobytes()
    assert b1 == b2
    open_tile(app, 0)
    app.handle_event(SET)
    b3 = render(app).tobytes()
    b4 = render(app).tobytes()
    assert b3 == b4


def test_screenshot_generator_runs(tmp_path):
    # Use the actual screenshot generator module
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        "gui_screenshots",
        Path(__file__).resolve().parents[2] / "tools" / "gui_screenshots.py",
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    paths = mod.generate(tmp_path)
    assert len(paths) >= 10
    for p in paths:
        assert p.exists()
        from PIL import Image
        with Image.open(p) as img:
            assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)
            assert img.mode == "RGB"
