"""Layout regression tests for GUI visual defects.

These tests guard against regressions of the gui/polish fixes: home description
truncation, misleading READY badges, adjustment hints on read-only screens,
and educational diagrams / unavailable explanations being clipped or hidden.
"""

from __future__ import annotations

import importlib

import pytest
from PIL import ImageChops

from simulator import (
    RENDER_HEIGHT,
    RENDER_WIDTH,
    GuiApp,
    Screen,
    render,
)
from simulator.model import ItemKind
from simulator.render import (
    CYAN_DIM,
    GREEN_DIM,
    RED_DIM,
    _footer_hint,
    text_width,
)

render_mod = importlib.import_module("simulator.render")  # the package re-exports render()


def _open_detail(app: GuiApp, tile_index: int, item_index: int) -> None:
    app.screen = Screen.HOME
    app.active_tile = None
    app.detail_key = None
    app.home_focus = tile_index
    app.home_index = tile_index
    app.handle_event("SET")
    screen = app.get_active_screen()
    screen.selected = item_index
    screen.clamp(app.VISIBLE_SETTINGS)
    app.handle_event("SET")


def _drawn_text(app: GuiApp) -> list[tuple[int, str]]:
    """(y, text) of every string the renderer draws for ``app``."""
    drawn = []
    real = render_mod.draw_text

    def spy(img, x, y, text, *args, **kwargs):
        drawn.append((y, text))
        return real(img, x, y, text, *args, **kwargs)

    with pytest.MonkeyPatch.context() as mp:
        mp.setattr(render_mod, "draw_text", spy)
        render(app)
    return drawn


def _all_detail_states():
    base = GuiApp()
    for t_idx, tile in enumerate(base.tiles):
        screen = base._screens[tile.id]
        for i_idx, item in enumerate(screen.items):
            app = GuiApp()
            _open_detail(app, t_idx, i_idx)
            yield app, tile.id, item.key


# --- home descriptions ---


def test_home_tile_descriptions_not_truncated():
    app = GuiApp()
    margin_x, gap, cols = 8, 6, 2
    tile_w = (RENDER_WIDTH - margin_x * 2 - gap) // cols
    for i, tile in enumerate(app.tiles):
        col = i % cols
        x0 = margin_x + col * (tile_w + gap)
        x1 = x0 + tile_w - 1
        text_x = x0 + 6 + 24 + 6
        max_px = x1 - text_x - 4
        assert text_width(tile.description, 1) <= max_px, (
            f"{tile.id} description {tile.description!r} exceeds {max_px}px"
        )


# --- badges ---


def test_home_has_no_misleading_ready_badge():
    app = GuiApp()
    img = render(app)
    # READY badge used GREEN_DIM; corrected badges use CYAN_DIM/RED_DIM.
    assert GREEN_DIM not in set(img.get_flattened_data())


def test_home_gated_and_host_badges_present():
    app = GuiApp()
    img = render(app)
    colors = set(img.get_flattened_data())
    assert RED_DIM in colors  # Fusion GATED
    assert CYAN_DIM in colors  # HOST tiles


# --- read-only / unavailable footer hints ---


def test_no_adjustment_hints_on_read_only_detail_screens():
    for app, tile_id, key in _all_detail_states():
        item = app.get_detail_item()
        hint = _footer_hint(app)
        if not item.is_available(app):
            assert "Edit" not in hint, (tile_id, key, hint)
            assert "Unavailable" in hint or "Return" in hint
        elif item.kind in (ItemKind.INFO, ItemKind.ACTION):
            assert "Edit" not in hint, (tile_id, key, hint)
        elif item.kind in (ItemKind.CHOICE, ItemKind.TOGGLE):
            assert "DIAL:Edit" in hint and "SET:Save" in hint, (tile_id, key, hint)


# --- diagrams and unavailable explanations ---


DIAGRAM_KEYS = {
    "grain", "halation", "bloom", "multi_frame", "zebra",
    "ev_comp", "tone_curve", "alignment", "super_resolution",
}


def test_educational_diagrams_visible_above_footer():
    for app, tile_id, key in _all_detail_states():
        if key not in DIAGRAM_KEYS:
            continue
        drawn = _drawn_text(app)
        assert any(text.startswith("DIAGRAM:") for _, text in drawn), \
            f"diagram label missing for {tile_id}.{key}"
        img = render(app)
        # The diagram's own pixels: what changes when the diagram is suppressed.
        with pytest.MonkeyPatch.context() as mp:
            mp.setattr(render_mod, "_DIAGRAM_KEYS", set())
            bare = render(app)
        box = ImageChops.difference(img.convert("RGB"), bare.convert("RGB")).getbbox()
        assert box is not None, f"diagram content missing for {tile_id}.{key}"
        assert box[3] <= RENDER_HEIGHT - 30, f"diagram reaches the footer for {tile_id}.{key}"


def test_unavailable_explanations_fully_visible():
    for app, tile_id, key in _all_detail_states():
        item = app.get_detail_item()
        if item.is_available(app):
            continue
        img = render(app)
        # WHY UNAVAILABLE label and reason are rendered in RED_DIM.
        found = any(
            img.getpixel((x, y)) == RED_DIM
            for y in range(60, RENDER_HEIGHT - 30)
            for x in range(8, 312)
        )
        assert found, f"unavailable explanation missing for {tile_id}.{key}"


def test_unavailable_note_sections_visible():
    # Available items that carry explicit unavailable/capability notes should
    # render them as NOTE text above the footer.
    for app, tile_id, key in _all_detail_states():
        item = app.get_detail_item()
        if not item.is_available(app) or not item.help.unavailable:
            continue
        drawn = _drawn_text(app)
        note_y = [y for y, text in drawn if text == "NOTE"]
        assert note_y, f"NOTE section missing for {tile_id}.{key}"
        below = [y for y, _ in drawn if note_y[0] < y < RENDER_HEIGHT - 30 - 8]
        assert below, f"NOTE text not drawn above the footer for {tile_id}.{key}"


# --- footer overflow / bounds ---


def _footer_has_unexpected_pixels(img):
    allowed = {
        (40, 43, 48), (28, 30, 34), (54, 58, 64), (72, 77, 85),
        (156, 161, 168), (214, 216, 220), (212, 160, 72), (132, 98, 46),
        (170, 86, 86), (110, 150, 160),
    }
    for y in range(RENDER_HEIGHT - 29, RENDER_HEIGHT):
        for x in range(RENDER_WIDTH):
            if img.getpixel((x, y)) not in allowed:
                return x, y, img.getpixel((x, y))
    return None


def test_no_footer_overflow_on_any_screen():
    # Home
    app = GuiApp()
    assert _footer_has_unexpected_pixels(render(app)) is None
    for i in range(len(app.tiles)):
        a = GuiApp()
        _open_detail(a, i, 0)
        a.handle_event("BACK")
        assert _footer_has_unexpected_pixels(render(a)) is None
    # All details
    for app, tile_id, key in _all_detail_states():
        bad = _footer_has_unexpected_pixels(render(app))
        assert bad is None, f"footer overflow on {tile_id}.{key}: {bad}"
