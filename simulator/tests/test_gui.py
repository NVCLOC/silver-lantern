"""Deterministic tests for the Silver Lantern 320x240 GUI simulator.

Covers navigation, settings changes, contextual help, rendering boundaries,
capability gating, and unavailable features.  Rendering tests exercise the
actual implemented renderer.
"""

from __future__ import annotations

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
from simulator.model import (
    CAP_CANON_EXPOSURE,
    CAP_FUSION,
    CAP_LIVE_IMAGE,
    CAP_LIVE_VIEW,
    CAP_MULTI_FRAME,
    ItemKind,
    tone_strip,
)
from simulator.render import (
    AMBER, CHARCOAL, CHARCOAL_2, CHARCOAL_3, CHARCOAL_4, RED_DIM, SILVER, SILVER_DIM,
    _clamp_text, _footer_hint, text_width,
)


# --- helpers ---

def open_tile(app: GuiApp, index: int) -> None:
    app.screen = Screen.HOME
    app.active_tile = None
    app.detail_key = None
    app.home_focus = index
    app.home_index = index
    app.handle_event(SET)


def open_detail(app: GuiApp, tile_index: int, item_index: int) -> None:
    open_tile(app, tile_index)
    screen = app.get_active_screen()
    screen.selected = item_index
    screen.clamp(app.VISIBLE_SETTINGS)
    app.handle_event(SET)


def colors(img):
    return set(img.get_flattened_data())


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
    open_tile(app, 0)  # Emulsion has 5 items
    screen = app.get_active_screen()
    assert screen.selected == 0
    app.handle_event(UP)
    assert screen.selected == len(screen.items) - 1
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


# --- detail/help navigation ---

def test_set_opens_detail_and_back_returns_to_tile():
    app = GuiApp()
    open_tile(app, 0)
    app.handle_event(SET)  # open detail for first item
    assert app.screen == Screen.DETAIL
    assert app.get_detail_item() is not None
    app.handle_event(BACK)
    assert app.screen == Screen.TILE
    assert app.detail_key is None


def test_dial_changes_draft_until_set_commits():
    app = GuiApp()
    open_detail(app, 0, 0)  # Profile choice
    item = app.get_setting("emulsion", "profile")
    assert app.draft == "Provia 100F" and item.value == "Provia 100F"
    app.handle_event(DOWN)
    assert app.draft == "Velvia 50" and item.value == "Provia 100F"
    app.handle_event(UP)
    app.handle_event(UP)  # wrap around
    assert app.draft == "T-Max 3200" and item.value == "Provia 100F"
    assert item.display_value(app) == "T-Max 3200"  # open row shows the draft
    app.handle_event(SET)
    assert item.value == "T-Max 3200"
    assert app.screen == Screen.TILE and app.draft is None


def test_back_discards_uncommitted_draft():
    app = GuiApp()
    open_detail(app, 0, 2)  # Halation toggle
    item = app.get_setting("emulsion", "halation")
    app.handle_event(DOWN)
    assert app.draft is True
    app.handle_event(BACK)  # MENU
    assert item.value is False and app.draft is None
    assert app.screen == Screen.TILE
    app.handle_event(SET)  # reopening starts from the saved value
    assert app.draft is False


def test_detail_toggle_changes_with_dial_and_commits_on_set():
    app = GuiApp()
    open_detail(app, 0, 2)  # Halation toggle
    item = app.get_setting("emulsion", "halation")
    assert item.value is False
    app.handle_event(DOWN)
    assert item.value is False and app.draft is True
    app.handle_event(UP)
    assert app.draft is False
    app.handle_event(DOWN)
    app.handle_event(SET)
    assert item.value is True


def test_set_on_info_row_returns_without_editing():
    app = GuiApp()
    open_detail(app, 5, 1)  # Display (info)
    app.handle_event(DOWN)
    assert app.draft == "320x240 logical"
    app.handle_event(SET)
    assert app.screen == Screen.TILE and app.get_setting("system", "display").value == "320x240 logical"


# --- settings changes ---

def test_emulsion_profile_wraps():
    app = GuiApp()
    open_detail(app, 0, 0)
    item = app.get_setting("emulsion", "profile")
    for _ in range(len(item.options)):
        app.handle_event(DOWN)
    assert app.draft == "Provia 100F"
    assert item.value == "Provia 100F"


def test_settings_change_persists_after_back():
    app = GuiApp()
    open_detail(app, 0, 0)
    app.handle_event(DOWN)  # draft: profile -> Velvia 50
    app.handle_event(SET)  # commit, detail -> tile
    app.handle_event(BACK)  # tile -> home
    assert app.get_setting("emulsion", "profile").value == "Velvia 50"
    open_tile(app, 0)
    assert app.get_setting("emulsion", "profile").value == "Velvia 50"


def test_develop_settings_functional():
    app = GuiApp()
    open_detail(app, 4, 0)  # White Balance
    wb = app.get_setting("develop", "white_balance")
    assert wb.value == "Daylight"
    app.handle_event(DOWN)
    app.handle_event(SET)
    assert wb.value == "Cloudy"
    app.handle_event(BACK)
    # contrast
    open_detail(app, 4, 1)
    contrast = app.get_setting("develop", "contrast")
    app.handle_event(DOWN)
    app.handle_event(SET)
    assert contrast.value == "+1"


def test_exposure_settings_functional():
    app = GuiApp()
    open_detail(app, 2, 2)  # Highlight Tone: editable, not Canon-owned
    tone = app.get_setting("exposure", "highlight_tone")
    assert tone.value is False
    app.handle_event(DOWN)
    app.handle_event(SET)
    assert tone.value is True
    # EV Comp stays with Canon: the row is listed but cannot be edited.
    ev = app.get_setting("exposure", "ev_comp")
    assert ev.value == "0.0" and not ev.is_available(app)


# --- terminology preservation ---

def test_required_terminology_present():
    app = GuiApp()
    labels = []
    for tid, sc in app._screens.items():
        for item in sc.items:
            labels.append(item.label)
    required = [
        "Halation",
        "Multi-Frame Merge",
        "Super Resolution",
        "Zebras",
        "Film Grain",
        "Push/Pull",
        "Frame Alignment",
        "Chroma NR",
        "Highlight Bloom",
    ]
    for term in required:
        assert any(term in l for l in labels), f"Missing terminology: {term}"


# --- help content ---

def test_every_adjustable_setting_has_help():
    app = GuiApp()
    for tid, sc in app._screens.items():
        for item in sc.items:
            h = item.help
            assert h.what, f"{tid}.{item.key} missing what"
            assert h.when, f"{tid}.{item.key} missing when"
            assert h.affects, f"{tid}.{item.key} missing affects"
            assert h.tradeoffs, f"{tid}.{item.key} missing tradeoffs"
            # Unavailable items must explain why unavailable
            if not item.is_available(app):
                reason = item.unavailable_reason(app) or h.unavailable
                assert reason, f"{tid}.{item.key} unavailable without reason"


def test_help_mentions_unavailable_reason_for_gated_items():
    app = GuiApp()
    for key in ("fusion_mode", "super_resolution", "alignment", "capture_count"):
        item = app.get_setting("fusion", key)
        assert not item.is_available(app)
        reason = item.unavailable_reason(app)
        assert "unavailable" in reason.lower()
    # Status is informational but should still explain Fusion is planned/unavailable.
    status = app.get_setting("fusion", "status")
    assert status.is_available(app)
    assert "unavailable" in (status.help.unavailable or status.help.tradeoffs).lower()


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
    assert app.screen == Screen.HOME


def test_fusion_controls_are_gated():
    app = GuiApp()
    assert app.capabilities[CAP_FUSION] is False
    for index, key in enumerate(("fusion_mode", "super_resolution", "alignment", "capture_count")):
        app = GuiApp()
        open_detail(app, 1, index)
        item = app.get_setting("fusion", key)
        assert not item.is_available(app)
        assert item.display_value(app) == "Unavailable"
        before = item.value
        assert "unavailable" in app.handle_event(SET).lower()
        assert "unavailable" in app.handle_event(DOWN).lower()
        assert item.value == before and app.draft == before


GATED_ITEMS = {
    ("exposure", "ev_comp"): CAP_CANON_EXPOSURE,
    ("exposure", "metering"): CAP_CANON_EXPOSURE,
    ("exposure", "zebra"): CAP_LIVE_IMAGE,
    ("low_light", "multi_frame"): CAP_MULTI_FRAME,
}


def test_exposure_zebra_and_multi_frame_are_gated():
    app = GuiApp()
    for (tile_id, key), capability in GATED_ITEMS.items():
        item = app.get_setting(tile_id, key)
        assert app.capabilities[capability] is False
        assert not item.is_available(app), key
        assert item.display_value(app) == "Unavailable"
        assert item.unavailable_reason(app), key


@pytest.mark.parametrize("tile_id,key", sorted(GATED_ITEMS))
def test_gated_exposure_rows_cannot_be_edited(tile_id, key):
    app = GuiApp()
    tile_index = [t.id for t in app.tiles].index(tile_id)
    open_detail(app, tile_index, [i.key for i in app._screens[tile_id].items].index(key))
    item = app.get_setting(tile_id, key)
    before = item.value
    status = app.handle_event(DOWN)
    assert item.unavailable_reason(app) == status
    app.handle_event(SET)
    assert item.value == before


def test_fusion_gated_detail_prevents_activation():
    app = GuiApp()
    open_detail(app, 1, 0)  # Fusion mode
    item = app.get_setting("fusion", "fusion_mode")
    before = item.value
    status = app.handle_event(SET)
    assert item.value == before
    assert "unavailable" in status.lower()
    status = app.handle_event(DOWN)
    assert item.value == before
    assert "unavailable" in status.lower()


def test_system_reports_capabilities_and_host_mode():
    app = GuiApp()
    assert app.get_setting("system", "live_view_cap").value == "Unavailable"
    assert app.get_setting("system", "fusion_cap").value == "Unavailable"
    assert app.get_setting("system", "host_mode").value == "Simulator"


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
        assert img.mode == "RGB"


def test_all_detail_screens_render_within_bounds():
    app = GuiApp()
    for t_idx, tile in enumerate(app.tiles):
        sc = app._screens[tile.id]
        for i_idx in range(len(sc.items)):
            a = GuiApp()
            open_detail(a, t_idx, i_idx)
            img = render(a)
            assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)
            assert img.mode == "RGB"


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
    assert list(img0.get_flattened_data()) != list(img1.get_flattened_data())
    assert AMBER in colors(img1)


def test_tile_selection_state_visible():
    app = GuiApp()
    open_tile(app, 0)
    img0 = render(app)
    app.handle_event(DOWN)
    img1 = render(app)
    assert list(img0.get_flattened_data()) != list(img1.get_flattened_data())


def test_detail_renders_help_sections():
    app = GuiApp()
    open_detail(app, 0, 2)  # Halation
    img = render(app)
    c = colors(img)
    assert AMBER in c
    assert SILVER in c or SILVER_DIM in c


def test_live_view_footer_always_present():
    app = GuiApp()
    imgs = [render(app)]
    for i in range(len(app.tiles)):
        a = GuiApp()
        open_tile(a, i)
        imgs.append(render(a))
    # also detail
    a = GuiApp()
    open_detail(a, 0, 0)
    imgs.append(render(a))
    y0 = RENDER_HEIGHT - 30
    for img in imgs:
        assert img.getpixel((0, y0)) == CHARCOAL_3              # separator line
        assert img.getpixel((2, y0 + 2)) == CHARCOAL_2          # footer fill
        assert img.getpixel((6, y0 + 5)) == CHARCOAL_4          # unfocused LV badge
        badge = img.crop((10, y0 + 11, 24, y0 + 20))
        assert SILVER_DIM in colors(badge)                      # "LV" text


def test_live_view_unavailable_has_dim_styling_when_not_focused():
    app = GuiApp()
    img = render(app)
    lv_box = img.crop((6, RENDER_HEIGHT - 25, 25, RENDER_HEIGHT - 5))
    box_colors = colors(lv_box)
    assert AMBER not in box_colors


def test_live_view_focused_has_amber_outline():
    app = GuiApp()
    app.home_focus = 6
    img = render(app)
    lv_area = img.crop((4, RENDER_HEIGHT - 27, 27, RENDER_HEIGHT - 3))
    assert AMBER in colors(lv_area)


def test_rendering_boundaries_long_text_clamped():
    app = GuiApp()
    app.status = "X" * 500
    img = render(app)
    assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)

    app2 = GuiApp()
    open_tile(app2, 0)
    screen = app2.get_active_screen()
    screen.items[0].description = "Y" * 500
    screen.items[0].label = "L" * 200
    screen.items[0].help.what = "W" * 500
    screen.items[0].help.when = "W" * 500
    screen.items[0].help.affects = "W" * 500
    screen.items[0].help.tradeoffs = "W" * 500
    img2 = render(app2)
    assert img2.size == (RENDER_WIDTH, RENDER_HEIGHT)
    # detail too
    app2.handle_event(SET)
    img3 = render(app2)
    assert img3.size == (RENDER_WIDTH, RENDER_HEIGHT)


def test_render_all_tiles_no_exceptions():
    app = GuiApp()
    for i in range(len(app.tiles)):
        a = GuiApp()
        open_tile(a, i)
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
    open_detail(app, 0, 0)
    app.handle_event(DOWN)
    b3 = render(app).tobytes()
    b4 = render(app).tobytes()
    assert b3 == b4


# --- screenshot generator ---

def test_screenshot_generator_runs(tmp_path):
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        "gui_screenshots",
        Path(__file__).resolve().parents[2] / "tools" / "gui_screenshots.py",
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    paths = mod.generate(tmp_path)
    assert len(paths) == 23
    names = [p.name for p in paths]
    assert names == [f"{i:02d}_{n}.png" for i, n in enumerate([
        "home",
        "home_live_view_focused",
        "live_view_unavailable",
        "emulsion",
        "emulsion_film_grain_help",
        "emulsion_halation_help",
        "emulsion_highlight_bloom_help",
        "emulsion_push_pull_adjusted",
        "fusion_gated",
        "fusion_super_resolution_unavailable",
        "fusion_frame_alignment_unavailable",
        "exposure",
        "exposure_ev_comp_adjusted",
        "exposure_zebras_help",
        "low_light",
        "low_light_chroma_nr_help",
        "low_light_multi_frame_merge_help",
        "develop",
        "develop_tone_curve_help",
        "develop_white_balance_adjusted",
        "system",
        "system_host_only_help",
        "system_live_view_capability",
    ], start=1)]
    for p in paths:
        assert p.exists()
        from PIL import Image
        with Image.open(p) as img:
            assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)
            assert img.mode == "RGB"


# --- new coverage: every screen, every setting, all help states ---

def test_every_setting_has_accessible_detail():
    app = GuiApp()
    for t_idx, tile in enumerate(app.tiles):
        sc = app._screens[tile.id]
        for i_idx, item in enumerate(sc.items):
            a = GuiApp()
            open_detail(a, t_idx, i_idx)
            assert a.screen == Screen.DETAIL
            assert a.get_detail_item().key == item.key
            img = render(a)
            assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)
            # BACK returns to tile
            a.handle_event(BACK)
            assert a.screen == Screen.TILE


def test_long_help_text_wraps_and_renders():
    app = GuiApp()
    open_detail(app, 0, 0)
    item = app.get_detail_item()
    item.help.what = "A very long explanation " * 20
    item.help.when = "When you need it " * 20
    item.help.affects = "It affects many things " * 20
    item.help.tradeoffs = "Tradeoffs abound " * 20
    img = render(app)
    assert img.size == (RENDER_WIDTH, RENDER_HEIGHT)


def test_footer_hint_does_not_overlap_lv():
    """Footer hint must stay right of LV label and not overflow."""
    app = GuiApp()
    # home, tile, detail, focused LV
    cases = []
    a = GuiApp(); cases.append(render(a))
    b = GuiApp(); open_tile(b, 0); cases.append(render(b))
    c = GuiApp(); open_detail(c, 0, 0); cases.append(render(c))
    d = GuiApp(); d.home_focus = 6; cases.append(render(d))
    y0 = RENDER_HEIGHT - 30
    label_end = 28 + text_width("LV unavailable", 1)
    for app_, img in zip((a, b, c, d), cases):
        hint = _clamp_text(_footer_hint(app_), RENDER_WIDTH - 8 - (label_end + 8), scale=1)
        hint_x = RENDER_WIDTH - 8 - text_width(hint, 1)
        assert hint_x >= label_end + 8
        # Nothing but footer fill between the LV label and the hint.
        gap = {img.getpixel((x, y)) for x in range(label_end + 1, hint_x)
               for y in range(y0 + 2, RENDER_HEIGHT - 1)}
        assert gap == {CHARCOAL_2}, gap
        hint_px = colors(img.crop((hint_x, y0 + 11, RENDER_WIDTH - 8, y0 + 20)))
        assert SILVER_DIM in hint_px


def test_host_only_items_identified_in_model():
    app = GuiApp()
    # All current simulator settings are host-only / disconnected from camera.
    for tid, sc in app._screens.items():
        for item in sc.items:
            assert item.host_only is True, f"{tid}.{item.key} should be host-only"


def test_capability_reporting_reflects_actual_state():
    app = GuiApp()
    assert app.get_setting("system", "live_view_cap").display_value(app) == "Unavailable"
    assert app.get_setting("system", "fusion_cap").display_value(app) == "Unavailable"
    assert app.capabilities[CAP_LIVE_VIEW] is False
    assert app.capabilities[CAP_FUSION] is False
    assert app.live_view.supported is False
    # The rows follow the capability state rather than a fixed string.
    app.capabilities[CAP_FUSION] = True
    app._screens = app._build_screens()
    assert app.get_setting("system", "fusion_cap").display_value(app) == "Available"
    assert app.get_setting("system", "live_view_cap").display_value(app) == "Unavailable"


# --- Develop tone strip and dial-only footer wording ---

def test_develop_has_tone_strip_test_row_after_tone_curve():
    app = GuiApp()
    items = app._screens["develop"].items
    row = items[-1]
    assert row.key == "tone_strip" and row.kind == ItemKind.ACTION
    assert row.display_value(app) == "Run"
    open_detail(app, 4, len(items) - 1)
    assert app.get_detail_item().key == "tone_strip"
    assert app.handle_event(SET) == "Tone strip at Contrast 0"
    assert app.screen == Screen.DETAIL  # the strip stays on screen
    assert render(app).size == (RENDER_WIDTH, RENDER_HEIGHT)


def test_tone_strip_follows_saved_contrast_like_gui_offline():
    # Same arithmetic as gui/offline/ui.c ui_step(): gain 2 + index, over 4.
    assert tone_strip("0") == [step * 17 for step in range(16)]  # neutral is identity
    assert tone_strip("+1")[7] == 117 and tone_strip("+1")[8] == 138
    assert tone_strip("-2")[0] == 64 and tone_strip("-2")[15] == 191
    assert tone_strip("+2")[0] == 0 and tone_strip("+2")[15] == 255


def test_develop_contrast_change_moves_the_strip_on_commit():
    app = GuiApp()
    open_detail(app, 4, 1)  # Contrast
    app.handle_event(UP)
    assert app.get_setting("develop", "contrast").value == "0"  # not committed yet
    app.handle_event(SET)
    assert app.get_setting("develop", "contrast").value == "-1"
    assert tone_strip("-1") != tone_strip("0")


def test_footer_hints_name_only_physical_controls():
    states = [GuiApp()]
    tile = GuiApp()
    open_tile(tile, 0)
    states.append(tile)
    editable = GuiApp()
    open_detail(editable, 0, 0)
    states.append(editable)
    unavailable = GuiApp()
    open_detail(unavailable, 1, 0)
    states.append(unavailable)
    info = GuiApp()
    open_detail(info, 5, 1)
    states.append(info)
    for app in states:
        hint = _footer_hint(app)
        assert "UP" not in hint and "DN" not in hint and "DOWN" not in hint, hint
    assert "DIAL:Edit" in _footer_hint(editable) and "SET:Save" in _footer_hint(editable)
    assert "MENU:Discard" in _footer_hint(editable)


def test_gated_capabilities_are_all_registered_and_false():
    app = GuiApp()
    for capability in (CAP_CANON_EXPOSURE, CAP_LIVE_IMAGE, CAP_MULTI_FRAME):
        assert app.capabilities[capability] is False
