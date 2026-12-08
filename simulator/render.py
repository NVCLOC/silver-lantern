"""Deterministic 320x240 renderer for the Silver Lantern GUI simulator.

Renders with Pillow using programmatic drawing only (no AI-generated assets,
no external font files).  A small built-in 5x7 bitmap font and 24x24 bitmap
icons keep rendering deterministic across environments.
"""

from __future__ import annotations

from io import BytesIO
from typing import List, Tuple

from PIL import Image, ImageDraw

from .icons import ICON_H, ICON_W, ICONS
from .model import GuiApp, ItemKind, Screen, tone_strip

RENDER_WIDTH = 320
RENDER_HEIGHT = 240

# Palette: compact photographic-instrument aesthetic.
CHARCOAL = (28, 30, 34)
CHARCOAL_2 = (40, 43, 48)
CHARCOAL_3 = (54, 58, 64)
CHARCOAL_4 = (72, 77, 85)
SILVER = (214, 216, 220)
SILVER_DIM = (156, 161, 168)
AMBER = (212, 160, 72)
AMBER_DIM = (132, 98, 46)
AMBER_BG = (74, 58, 34)
RED_DIM = (170, 86, 86)
GREEN_DIM = (110, 150, 110)
CYAN_DIM = (110, 150, 160)

# 5x7 bitmap font, ASCII 32..126. Each glyph is 7 rows, each row 5 bits (MSB left).
_FONT_5X7 = {
    " ": [0, 0, 0, 0, 0, 0, 0],
    "!": [0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04],
    '"': [0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00],
    "#": [0x0A, 0x1F, 0x0A, 0x0A, 0x1F, 0x0A, 0x00],
    "$": [0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04],
    "%": [0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03],
    "&": [0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D],
    "'": [0x06, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00],
    "(": [0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02],
    ")": [0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08],
    "*": [0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00],
    "+": [0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00],
    ",": [0x00, 0x00, 0x00, 0x00, 0x06, 0x04, 0x08],
    "-": [0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00],
    ".": [0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06],
    "/": [0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10],
    "0": [0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E],
    "1": [0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "2": [0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F],
    "3": [0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E],
    "4": [0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02],
    "5": [0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E],
    "6": [0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E],
    "7": [0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08],
    "8": [0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E],
    "9": [0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C],
    ":": [0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00],
    ";": [0x00, 0x06, 0x06, 0x00, 0x06, 0x04, 0x08],
    "<": [0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02],
    "=": [0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00],
    ">": [0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08],
    "?": [0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04],
    "@": [0x0E, 0x11, 0x01, 0x0D, 0x15, 0x15, 0x0E],
    "A": [0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    "B": [0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E],
    "C": [0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E],
    "D": [0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C],
    "E": [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F],
    "F": [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10],
    "G": [0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F],
    "H": [0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    "I": [0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "J": [0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C],
    "K": [0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11],
    "L": [0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F],
    "M": [0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11],
    "N": [0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11],
    "O": [0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    "P": [0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10],
    "Q": [0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D],
    "R": [0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11],
    "S": [0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E],
    "T": [0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04],
    "U": [0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    "V": [0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04],
    "W": [0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A],
    "X": [0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11],
    "Y": [0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04],
    "Z": [0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F],
    "[": [0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E],
    "\\": [0x10, 0x10, 0x08, 0x04, 0x02, 0x01, 0x01],
    "]": [0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E],
    "^": [0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00],
    "_": [0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F],
    "`": [0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00],
    "a": [0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F],
    "b": [0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E],
    "c": [0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E],
    "d": [0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F],
    "e": [0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E],
    "f": [0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08],
    "g": [0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E],
    "h": [0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11],
    "i": [0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E],
    "j": [0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C],
    "k": [0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12],
    "l": [0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "m": [0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11],
    "n": [0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11],
    "o": [0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E],
    "p": [0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10],
    "q": [0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01],
    "r": [0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10],
    "s": [0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E],
    "t": [0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06],
    "u": [0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D],
    "v": [0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04],
    "w": [0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A],
    "x": [0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11],
    "y": [0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E],
    "z": [0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F],
    "{": [0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02],
    "|": [0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04],
    "}": [0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08],
    "~": [0x00, 0x08, 0x15, 0x02, 0x00, 0x00, 0x00],
}


def _glyph(ch: str):
    return _FONT_5X7.get(ch, _FONT_5X7.get("?", _FONT_5X7[" "]))


def text_width(text: str, scale: int = 1, spacing: int = 1) -> int:
    if not text:
        return 0
    return len(text) * (5 * scale + spacing * scale) - spacing * scale


def draw_text(
    img: Image.Image,
    x: int,
    y: int,
    text: str,
    color: Tuple[int, int, int],
    scale: int = 1,
    spacing: int = 1,
) -> int:
    """Draw text with the built-in bitmap font. Returns x after last char."""
    px = img.load()
    w, h = img.size
    advance = (5 + spacing) * scale
    cx = x
    for ch in text:
        glyph = _glyph(ch)
        for row, bits in enumerate(glyph):
            for col in range(5):
                if bits & (1 << (4 - col)):
                    for sy in range(scale):
                        for sx in range(scale):
                            px_x = cx + col * scale + sx
                            px_y = y + row * scale + sy
                            if 0 <= px_x < w and 0 <= px_y < h:
                                px[px_x, px_y] = color
        cx += advance
    return cx


def draw_rect(draw: ImageDraw.ImageDraw, xy, fill=None, outline=None):
    draw.rectangle(xy, fill=fill, outline=outline)


def draw_icon(img: Image.Image, x: int, y: int, icon_rows, color: Tuple[int, int, int]) -> None:
    px = img.load()
    w, h = img.size
    for row_i, bits in enumerate(icon_rows[:ICON_H]):
        for col in range(ICON_W):
            if bits & (1 << (ICON_W - 1 - col)):
                px_x, px_y = x + col, y + row_i
                if 0 <= px_x < w and 0 <= px_y < h:
                    px[px_x, px_y] = color


def _clamp_text(text: str, max_px: int, scale: int = 1, spacing: int = 1) -> str:
    if text_width(text, scale, spacing) <= max_px:
        return text
    ell = "..."
    for i in range(len(text), -1, -1):
        candidate = text[:i] + ell
        if text_width(candidate, scale, spacing) <= max_px:
            return candidate
    return ell


def wrap_text(text: str, max_px: int, scale: int = 1, spacing: int = 1) -> List[str]:
    if not text:
        return [""]
    words = text.split()
    lines: List[str] = []
    cur = ""
    for word in words:
        trial = word if not cur else cur + " " + word
        if text_width(trial, scale, spacing) <= max_px:
            cur = trial
        else:
            if cur:
                lines.append(cur)
            # If a single word is too long, hard clamp it.
            if text_width(word, scale, spacing) > max_px:
                lines.append(_clamp_text(word, max_px, scale, spacing))
                cur = ""
            else:
                cur = word
    if cur:
        lines.append(cur)
    return lines or [""]


def _draw_header(draw: ImageDraw.ImageDraw, img: Image.Image, app: GuiApp) -> None:
    draw_rect(draw, (0, 0, RENDER_WIDTH - 1, 28), fill=CHARCOAL_2)
    draw.line((0, 28, RENDER_WIDTH - 1, 28), fill=AMBER_DIM)
    draw_text(img, 8, 7, "SILVER LANTERN", AMBER, scale=2, spacing=1)
    label = "HOME"
    if app.screen == Screen.TILE:
        sc = app.get_active_screen()
        label = sc.title.upper() if sc else "HOME"
    elif app.screen == Screen.DETAIL:
        item = app.get_detail_item()
        label = "DETAIL" if item else "DETAIL"
    tw = text_width(label, scale=1)
    draw_text(img, RENDER_WIDTH - 8 - tw, 11, label, SILVER_DIM, scale=1)


def _draw_footer(draw: ImageDraw.ImageDraw, img: Image.Image, app: GuiApp) -> None:
    y0 = RENDER_HEIGHT - 30
    draw.line((0, y0, RENDER_WIDTH - 1, y0), fill=CHARCOAL_3)
    draw_rect(draw, (0, y0 + 1, RENDER_WIDTH - 1, RENDER_HEIGHT - 1), fill=CHARCOAL_2)

    lv = app.live_view
    focused = app.is_live_view_focused()
    box_fill = CHARCOAL_3 if focused else CHARCOAL_2
    box_outline = AMBER if focused else (CHARCOAL_4 if not lv.supported else AMBER_DIM)
    text_color = AMBER if focused or lv.supported else SILVER_DIM
    msg = "Live View" if lv.supported else "LV unavailable"

    draw_rect(draw, (6, y0 + 5, 24, y0 + 25), fill=box_fill, outline=box_outline)
    if focused:
        draw_rect(draw, (5, y0 + 4, 25, y0 + 26), outline=AMBER)
    draw_text(img, 10, y0 + 11, "LV", text_color, scale=1)
    draw_text(img, 28, y0 + 11, msg, text_color, scale=1)

    # Navigation hint / status on the right. Keep clear of left LV area.
    hint = _footer_hint(app)
    left_boundary = 28 + text_width(msg, 1) + 8
    max_status_px = RENDER_WIDTH - 8 - left_boundary
    if max_status_px < 40:
        max_status_px = 40
    hint = _clamp_text(hint, max_status_px, scale=1)
    tw = text_width(hint, scale=1)
    draw_text(img, RENDER_WIDTH - 8 - tw, y0 + 11, hint, SILVER_DIM, scale=1)


def _footer_hint(app: GuiApp) -> str:
    # Physical controls only: the rear dial moves, SET opens or commits, MENU backs out.
    if app.screen == Screen.HOME:
        return "DIAL:Move SET:Open"
    if app.screen == Screen.TILE:
        return "DIAL:Move SET:Open MENU:Home"
    if app.screen == Screen.DETAIL:
        item = app.get_detail_item()
        if item and not item.is_available(app):
            return "MENU:Return Unavailable"
        if item and item.kind == ItemKind.INFO:
            return "MENU:Return"
        if item and item.kind == ItemKind.ACTION:
            return "SET:Run MENU:Return"
        return "DIAL:Edit SET:Save MENU:Discard"
    return app.status


def _draw_home(draw: ImageDraw.ImageDraw, img: Image.Image, app: GuiApp) -> None:
    margin_x = 8
    margin_y = 34
    gap = 6
    cols = 2
    tile_w = (RENDER_WIDTH - margin_x * 2 - gap) // cols
    tile_h = 52
    for i, tile in enumerate(app.tiles):
        row = i // cols
        col = i % cols
        x0 = margin_x + col * (tile_w + gap)
        y0 = margin_y + row * (tile_h + gap)
        x1 = x0 + tile_w - 1
        y1 = y0 + tile_h - 1
        selected = (i == app.home_index) and not app.is_live_view_focused()
        fill = CHARCOAL_3 if selected else CHARCOAL_2
        outline = AMBER if selected else CHARCOAL_3
        draw_rect(draw, (x0, y0, x1, y1), fill=fill, outline=outline)
        if selected:
            draw_rect(draw, (x0 - 1, y0 - 1, x1 + 1, y1 + 1), outline=AMBER_DIM)

        icon = ICONS.get(tile.id)
        icon_x = x0 + 6
        icon_y = y0 + 6
        icon_color = AMBER if selected else SILVER_DIM
        if icon:
            draw_icon(img, icon_x, icon_y, icon, icon_color)

        text_x = icon_x + ICON_W + 6
        label_color = AMBER if selected else SILVER
        draw_text(img, text_x, y0 + 7, tile.label.upper(), label_color, scale=1)
        desc = _clamp_text(tile.description, x1 - text_x - 4, scale=1)
        draw_text(img, text_x, y0 + 19, desc, SILVER_DIM, scale=1)

        # Capability/state badge
        if tile.id == "fusion" and not app.capabilities.get("fusion", False):
            _draw_badge(draw, img, text_x, y0 + 32, "GATED", RED_DIM)
        else:
            _draw_badge(draw, img, text_x, y0 + 32, "HOST", CYAN_DIM)

        if selected:
            draw_text(img, x1 - 10, y0 + 6, ">", AMBER, scale=1)


def _draw_badge(draw, img, x, y, text, color):
    tw = text_width(text, 1)
    draw_rect(draw, (x - 2, y - 2, x + tw + 2, y + 9), outline=color)
    draw_text(img, x, y, text, color, scale=1)


def _draw_tile_screen(draw: ImageDraw.ImageDraw, img: Image.Image, app: GuiApp) -> None:
    screen = app.get_active_screen()
    if screen is None:
        draw_text(img, 12, 40, "No screen", RED_DIM, scale=1)
        return
    draw_text(img, 10, 34, screen.title.upper(), SILVER, scale=1)
    # small context line
    tile = app.get_active_tile()
    if tile:
        ctx = _clamp_text(tile.description, RENDER_WIDTH - 20, 1)
        draw_text(img, 10, 44, ctx, SILVER_DIM, scale=1)
    draw.line((10, 54, RENDER_WIDTH - 10, 54), fill=CHARCOAL_3)

    items = screen.items
    screen.clamp(app.VISIBLE_SETTINGS)
    visible = screen.visible_items(app.VISIBLE_SETTINGS)
    y = 58
    row_h = 28
    for idx, item in visible:
        selected = idx == screen.selected
        available = item.is_available(app)
        x0, y0, x1, y1 = 8, y, RENDER_WIDTH - 9, y + row_h - 2
        fill = CHARCOAL_3 if selected else CHARCOAL_2
        outline = AMBER if selected else CHARCOAL_3
        draw_rect(draw, (x0, y0, x1, y1), fill=fill, outline=outline)
        if selected:
            draw_rect(draw, (x0 - 1, y0 - 1, x1 + 1, y1 + 1), outline=AMBER_DIM)

        label_color = AMBER if selected else (SILVER if available else SILVER_DIM)
        value_color = AMBER if selected and available else (SILVER_DIM if available else RED_DIM)
        prefix = ">" if selected else " "
        label = _clamp_text(f"{prefix} {item.label}", 168, scale=1)
        draw_text(img, x0 + 4, y0 + 4, label, label_color, scale=1)
        val = _clamp_text(item.display_value(app), 108, scale=1)
        vw = text_width(val, scale=1)
        draw_text(img, x1 - 6 - vw, y0 + 4, val, value_color, scale=1)

        note = item.unavailable_reason(app) if not available else item.description
        if not available:
            note_color = RED_DIM
        elif item.host_only:
            note_color = SILVER_DIM
        else:
            note_color = SILVER_DIM
        note = _clamp_text(note, RENDER_WIDTH - 36, scale=1)
        draw_text(img, x0 + 14, y0 + 15, note, note_color, scale=1)
        y += row_h

    # scroll indicators
    if screen.scroll > 0:
        draw_text(img, RENDER_WIDTH - 18, 56, "^", AMBER, scale=1)
    if screen.scroll + app.VISIBLE_SETTINGS < len(items):
        draw_text(img, RENDER_WIDTH - 18, 58 + app.VISIBLE_SETTINGS * row_h - 12, "v", AMBER, scale=1)


_DIAGRAM_KEYS = {
    "grain", "halation", "bloom", "multi_frame", "zebra",
    "ev_comp", "tone_curve", "alignment", "super_resolution", "tone_strip",
}
_DIAGRAM_H = {
    "grain": 30, "halation": 27, "bloom": 27, "multi_frame": 30,
    "zebra": 27, "ev_comp": 30, "tone_curve": 33, "alignment": 23, "super_resolution": 27,
    "tone_strip": 26,
}


def _section_height(text: str, max_w: int, line_h: int) -> int:
    if not text:
        return 0
    lines = wrap_text(text, max_w, 1)
    return line_h + len(lines) * line_h + 2


def _draw_detail_screen(draw: ImageDraw.ImageDraw, img: Image.Image, app: GuiApp) -> None:
    screen = app.get_active_screen()
    item = app.get_detail_item()
    if screen is None or item is None:
        draw_text(img, 12, 40, "No detail", RED_DIM, scale=1)
        return

    available = item.is_available(app)
    # Title area
    draw_text(img, 10, 34, _clamp_text(item.label.upper(), RENDER_WIDTH - 20, 1), SILVER, 1)
    val = item.display_value(app)
    val_color = RED_DIM if not available else AMBER
    val_txt = _clamp_text(val, 120, 1)
    vtw = text_width(val_txt, 1)
    draw_text(img, RENDER_WIDTH - 10 - vtw, 34, val_txt, val_color, 1)
    draw.line((10, 45, RENDER_WIDTH - 10, 45), fill=CHARCOAL_3)

    # Status badges
    badge_x = 10
    if available:
        _draw_badge(draw, img, badge_x, 50, "HOST-ONLY" if item.host_only else "AVAILABLE", CYAN_DIM if item.host_only else GREEN_DIM)
        badge_x += text_width("HOST-ONLY" if item.host_only else "AVAILABLE", 1) + 10
    else:
        _draw_badge(draw, img, badge_x, 50, "UNAVAILABLE", RED_DIM)
        badge_x += text_width("UNAVAILABLE", 1) + 10
    if item.kind in (ItemKind.CHOICE, ItemKind.TOGGLE):
        _draw_badge(draw, img, badge_x, 50, "ADJUSTABLE", SILVER_DIM)
    elif item.kind == ItemKind.ACTION:
        _draw_badge(draw, img, badge_x, 50, "ACTION", SILVER_DIM)
    else:
        _draw_badge(draw, img, badge_x, 50, "INFO", SILVER_DIM)

    # Help content area
    y = 66
    max_w = RENDER_WIDTH - 20
    line_h = 9
    footer_top = RENDER_HEIGHT - 30
    bottom_limit = footer_top - 2  # keep 2px clear of footer line

    h = item.help
    has_diagram = item.key in _DIAGRAM_KEYS
    diagram_h = _DIAGRAM_H.get(item.key, 30) if has_diagram else 0

    # Build sections. Unavailable explanation and diagram must be fully visible.
    sections = [
        ("WHAT", h.what, SILVER, AMBER_DIM, True),
        ("WHEN", h.when, SILVER_DIM, AMBER_DIM, False),
        ("AFFECTS", h.affects, SILVER_DIM, AMBER_DIM, False),
        ("TRADEOFFS", h.tradeoffs, SILVER_DIM, AMBER_DIM, False),
    ]
    if not available:
        reason = item.unavailable_reason(app) or h.unavailable
        sections.append(("WHY UNAVAILABLE", reason, RED_DIM, RED_DIM, True))
    elif h.unavailable:
        sections.append(("NOTE", h.unavailable, SILVER_DIM, AMBER_DIM, True))

    # Reserve space for diagram and required tail sections (unavailable/note).
    required_tail = 0
    for label, text, color, lcolor, required in sections:
        if required and label != "WHAT":
            required_tail += _section_height(text, max_w, line_h)
    required_tail += diagram_h

    available_h = bottom_limit - y
    # If content doesn't fit, shrink optional sections by tightening spacing and
    # dropping lowest-priority optional sections (WHEN, AFFECTS) first.
    def total_h(secs, gap):
        return sum(_section_height(t, max_w, line_h) - 2 + gap for _, t, _, _, _ in secs if t)

    # Try to fit with normal gap=2, then gap=1, then drop optional sections.
    gap = 2
    optional_order = ["WHEN", "AFFECTS", "TRADEOFFS"]  # drop order
    active = list(sections)
    for g in (2, 1):
        gap = g
        active = list(sections)
        for drop_label in optional_order:
            if total_h(active, gap) + diagram_h <= available_h:
                break
            active = [(l, t, c, lc, r) for l, t, c, lc, r in active if not (l == drop_label and not r)]
        if total_h(active, gap) + diagram_h <= available_h:
            break
    # As last resort, keep only required sections plus WHAT so required
    # explanations and diagrams remain fully visible.
    if total_h(active, gap) + diagram_h > available_h:
        active = [(l, t, c, lc, r) for l, t, c, lc, r in active if r or l == "WHAT"]

    def draw_section(label, text, color=SILVER_DIM, label_color=AMBER_DIM, required=False):
        nonlocal y
        if not text:
            return
        # Required sections must be fully visible: do not truncate.
        lines = wrap_text(text, max_w, 1)
        needed = line_h + len(lines) * line_h + gap
        if not required and y + needed > bottom_limit - (diagram_h if has_diagram else 0):
            # try to fit partial
            remaining = bottom_limit - (diagram_h if has_diagram else 0) - y - line_h - line_h
            if remaining < line_h:
                return
            max_lines = max(1, remaining // line_h)
            lines = lines[:max_lines]
            draw_text(img, 10, y, label, label_color, 1)
            y += line_h
            for line in lines[:-1]:
                if y + line_h > bottom_limit:
                    break
                draw_text(img, 10, y, line, color, 1)
                y += line_h
            if y + line_h <= bottom_limit:
                draw_text(img, 10, y, "...", SILVER_DIM, 1)
                y += line_h
            y += gap
            return
        # required or fits
        if y + line_h > bottom_limit:
            return
        draw_text(img, 10, y, label, label_color, 1)
        y += line_h
        for line in lines:
            if y + line_h > bottom_limit and not required:
                draw_text(img, 10, y, "...", SILVER_DIM, 1)
                y += line_h
                y += gap
                return
            if y + line_h > bottom_limit + line_h:
                # even required: clamp to bottom limit to avoid footer overflow
                break
            draw_text(img, 10, y, line, color, 1)
            y += line_h
        y += gap

    for label, text, color, lcolor, required in active:
        draw_section(label, text, color, lcolor, required)

    # Diagrams for specific settings - always draw if present and space permits.
    if has_diagram:
        diagram_y = y
        max_diagram_y = bottom_limit - diagram_h
        if diagram_y > max_diagram_y:
            diagram_y = max(66, max_diagram_y)
        if diagram_y + diagram_h <= bottom_limit:
            _draw_setting_diagram(draw, img, app, item, diagram_y, bottom_limit)


def _draw_setting_diagram(draw, img, app, item, y_top, y_bottom):
    """Draw small explanatory diagrams for selected settings."""
    if y_bottom - y_top < 20:
        return
    key = item.key
    x = 10
    # Common diagram area
    if key == "tone_strip":
        _diagram_tone_strip(draw, img, x, y_top, app.get_setting("develop", "contrast").value)
    elif key == "grain":
        _diagram_grain(draw, img, x, y_top)
    elif key == "halation":
        _diagram_halation(draw, img, x, y_top)
    elif key == "bloom":
        _diagram_bloom(draw, img, x, y_top)
    elif key == "multi_frame":
        _diagram_multi_frame(draw, img, x, y_top)
    elif key == "zebra":
        _diagram_zebra(draw, img, x, y_top)
    elif key == "ev_comp":
        _diagram_ev(draw, img, x, y_top)
    elif key == "tone_curve":
        _diagram_tone_curve(draw, img, x, y_top)
    elif key == "alignment":
        _diagram_alignment(draw, img, x, y_top)
    elif key == "super_resolution":
        _diagram_super_res(draw, img, x, y_top)


def _diagram_tone_strip(draw, img, x, y, contrast):
    draw_text(img, x, y, "DIAGRAM: Tone strip at saved Contrast", AMBER_DIM, 1)
    y += 10
    for i, v in enumerate(tone_strip(contrast)):
        bx = x + i * 18
        draw_rect(draw, (bx, y, bx + 15, y + 14), fill=(v, v, v), outline=SILVER_DIM)


def _diagram_grain(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: Film Grain", AMBER_DIM, 1)
    y += 10
    # three boxes: Off, Low, High
    labels = ["Off", "Low", "High"]
    for i, lab in enumerate(labels):
        bx = x + i * 52
        draw_rect(draw, (bx, y, bx + 40, y + 24), outline=SILVER_DIM)
        draw_text(img, bx + 2, y + 27, lab, SILVER_DIM, 1)
        # deterministic "grain" dots
        px = img.load()
        density = [0, 5, 14][i]
        seed = 1234 + i * 777
        for n in range(density):
            seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
            dx = 2 + seed % 36
            seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
            dy = 2 + seed % 20
            px_x, px_y = bx + dx, y + dy
            if 0 <= px_x < RENDER_WIDTH and 0 <= px_y < RENDER_HEIGHT:
                px[px_x, px_y] = SILVER if i > 0 else SILVER_DIM


def _diagram_halation(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: Halation", AMBER_DIM, 1)
    y += 10
    # bright edge with red glow
    draw_rect(draw, (x, y, x + 60, y + 24), fill=(20, 20, 22), outline=SILVER_DIM)
    draw_rect(draw, (x + 30, y + 2, x + 58, y + 22), fill=(230, 230, 220))
    # red halo around edge
    for i in range(3):
        c = (160 - i * 30, 50 - i * 10, 50 - i * 10)
        draw.line((x + 29 - i, y + 2, x + 29 - i, y + 22), fill=c)
    draw_text(img, x + 64, y + 2, "Bright edge", SILVER_DIM, 1)
    draw_text(img, x + 64, y + 12, "Red glow", (170, 86, 86), 1)


def _diagram_bloom(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: Highlight Bloom", AMBER_DIM, 1)
    y += 10
    draw_rect(draw, (x, y, x + 60, y + 24), fill=(20, 20, 22), outline=SILVER_DIM)
    # bright center with soft spread
    for r in range(10, 0, -1):
        v = 80 + r * 15
        c = (min(255, v), min(255, v), min(255, v))
        draw.ellipse((x + 30 - r, y + 12 - r // 2, x + 30 + r, y + 12 + r // 2), fill=c)
    draw_text(img, x + 64, y + 2, "Soft spread", SILVER_DIM, 1)
    draw_text(img, x + 64, y + 12, "around highlights", SILVER_DIM, 1)


def _diagram_multi_frame(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: Multi-Frame Merge", AMBER_DIM, 1)
    y += 10
    # noisy frames -> cleaner
    for i in range(3):
        bx = x + i * 18
        draw_rect(draw, (bx, y, bx + 14, y + 20), outline=SILVER_DIM)
        px = img.load()
        seed = 42 + i * 31
        for n in range(18 - i * 5):
            seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
            dx = 1 + seed % 12
            seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
            dy = 1 + seed % 18
            px_x, px_y = bx + dx, y + dy
            if 0 <= px_x < RENDER_WIDTH and 0 <= px_y < RENDER_HEIGHT:
                px[px_x, px_y] = SILVER_DIM
    draw_text(img, x + 58, y + 7, "->", AMBER, 1)
    draw_rect(draw, (x + 74, y, x + 94, y + 20), outline=AMBER)
    draw_text(img, x + 98, y + 2, "Less noise", SILVER_DIM, 1)
    draw_text(img, x + 98, y + 12, "More detail", SILVER_DIM, 1)


def _diagram_zebra(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: Zebras", AMBER_DIM, 1)
    y += 10
    draw_rect(draw, (x, y, x + 60, y + 24), fill=(50, 50, 55), outline=SILVER_DIM)
    # bright area with zebra stripes
    draw_rect(draw, (x + 30, y + 2, x + 58, y + 22), fill=(210, 210, 210))
    for sx in range(x + 30, x + 58, 4):
        draw.line((sx, y + 2, sx, y + 22), fill=(40, 40, 40))
    draw_text(img, x + 64, y + 2, "Striped = clipping", SILVER_DIM, 1)
    draw_text(img, x + 64, y + 12, "warning only", SILVER_DIM, 1)


def _diagram_ev(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: EV Comp", AMBER_DIM, 1)
    y += 10
    for i, (lab, val) in enumerate([("-1", 70), ("0", 130), ("+1", 190)]):
        bx = x + i * 44
        c = (val, val, val)
        draw_rect(draw, (bx, y, bx + 36, y + 24), fill=c, outline=SILVER_DIM)
        draw_text(img, bx + 10, y + 27, lab, SILVER_DIM, 1)


def _diagram_tone_curve(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: Tone Curve", AMBER_DIM, 1)
    y += 10
    # small axes and curve
    bx, by, bw, bh = x, y, 48, 30
    draw_rect(draw, (bx, by, bx + bw, by + bh), outline=SILVER_DIM)
    # diagonal reference
    draw.line((bx + 2, by + bh - 2, bx + bw - 2, by + 2), fill=CHARCOAL_4)
    # filmic-like curve
    pts = [(0, 28), (8, 24), (18, 16), (30, 8), (40, 4), (46, 3)]
    for i in range(len(pts) - 1):
        x1p, y1p = pts[i]
        x2p, y2p = pts[i + 1]
        draw.line((bx + 2 + x1p, by + y1p, bx + 2 + x2p, by + y2p), fill=AMBER)
    draw_text(img, bx + bw + 6, y + 2, "Maps input", SILVER_DIM, 1)
    draw_text(img, bx + bw + 6, y + 12, "to output tone", SILVER_DIM, 1)


def _diagram_alignment(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: Frame Alignment", AMBER_DIM, 1)
    y += 10
    draw_rect(draw, (x, y, x + 28, y + 20), outline=SILVER_DIM)
    draw_rect(draw, (x + 4, y + 4, x + 16, y + 16), outline=SILVER)
    draw_rect(draw, (x + 32, y, x + 60, y + 20), outline=SILVER_DIM)
    draw_rect(draw, (x + 38, y + 2, x + 50, y + 14), outline=SILVER)
    draw_text(img, x + 64, y + 2, "Misaligned", SILVER_DIM, 1)
    draw_text(img, x + 64, y + 12, "frames -> align", SILVER_DIM, 1)


def _diagram_super_res(draw, img, x, y):
    draw_text(img, x, y, "DIAGRAM: Super Resolution", AMBER_DIM, 1)
    y += 10
    draw_rect(draw, (x, y, x + 24, y + 24), outline=SILVER_DIM)
    # coarse pixels
    for ry in range(0, 24, 6):
        for rx in range(0, 24, 6):
            c = (90 + (rx * 7 + ry * 3) % 80,) * 3
            draw_rect(draw, (x + rx, y + ry, x + rx + 5, y + ry + 5), fill=c)
    draw_text(img, x + 28, y + 9, "->", AMBER, 1)
    draw_rect(draw, (x + 44, y, x + 68, y + 24), outline=AMBER)
    for ry in range(0, 24, 3):
        for rx in range(0, 24, 3):
            c = (100 + (rx * 9 + ry * 5) % 90,) * 3
            draw_rect(draw, (x + 44 + rx, y + ry, x + 44 + rx + 2, y + ry + 2), fill=c)
    draw_text(img, x + 72, y + 2, "More detail", SILVER_DIM, 1)
    draw_text(img, x + 72, y + 12, "from frames", SILVER_DIM, 1)


def render(app: GuiApp) -> Image.Image:
    """Render the current GUI state to a 320x240 RGB image."""
    img = Image.new("RGB", (RENDER_WIDTH, RENDER_HEIGHT), CHARCOAL)
    draw = ImageDraw.Draw(img)
    _draw_header(draw, img, app)
    if app.screen == Screen.HOME:
        _draw_home(draw, img, app)
    elif app.screen == Screen.TILE:
        _draw_tile_screen(draw, img, app)
    elif app.screen == Screen.DETAIL:
        _draw_detail_screen(draw, img, app)
    _draw_footer(draw, img, app)
    return img


def render_png_bytes(app: GuiApp) -> bytes:
    img = render(app)
    buf = BytesIO()
    img.save(buf, format="PNG")
    return buf.getvalue()
