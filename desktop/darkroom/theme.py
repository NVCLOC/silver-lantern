"""Programmatic darkroom visual identity.

No image assets are used for the interface: the palette, rules and a small
aperture mark are drawn with Tk widgets. The identity stays close to the
original Silver Lantern darkroom: charcoal panels, warm amber safelight and a
muted green confirmation colour.
"""

from __future__ import annotations

import tkinter as tk
from tkinter import ttk

BG = "#161616"
PANEL = "#1f1f1f"
PANEL_2 = "#252525"
CARD = "#232323"
RULE = "#343434"
FG = "#d8d8d8"
MUTED = "#8d8d8d"
ACCENT = "#e0a84a"
ACCENT_DARK = "#5a4320"
DANGER = "#d06a5a"
OK = "#8fbf7f"
INFO = "#8fb4d0"

FONT = "Segoe UI"
MONO = "Consolas"


def configure_styles(root: tk.Misc) -> ttk.Style:
    style = ttk.Style(root)
    try:
        style.theme_use("clam")
    except tk.TclError:
        pass
    style.configure(".", background=BG, foreground=FG, fieldbackground=PANEL_2,
                    troughcolor=PANEL, bordercolor="#3a3a3a", lightcolor=PANEL,
                    darkcolor=PANEL)
    style.configure("TFrame", background=BG)
    style.configure("Panel.TFrame", background=PANEL)
    style.configure("Card.TFrame", background=CARD)
    style.configure("Dock.TFrame", background=PANEL)
    style.configure("Rule.TFrame", background=RULE)
    style.configure("TLabel", background=BG, foreground=FG)
    style.configure("Muted.TLabel", background=BG, foreground=MUTED)
    style.configure("Panel.TLabel", background=PANEL, foreground=FG)
    style.configure("Card.TLabel", background=CARD, foreground=FG)
    style.configure("Dock.TLabel", background=PANEL, foreground=FG)
    style.configure("DockMuted.TLabel", background=PANEL, foreground=MUTED)
    style.configure("Accent.TLabel", background=BG, foreground=ACCENT,
                    font=(FONT, 10, "bold"))
    style.configure("DockTitle.TLabel", background=PANEL, foreground=ACCENT,
                    font=(FONT, 10, "bold"))
    style.configure("Title.TLabel", background=BG, foreground=FG,
                    font=(FONT, 16, "bold"))
    style.configure("Subtitle.TLabel", background=BG, foreground=MUTED,
                    font=(FONT, 9))
    style.configure("TButton", background=PANEL_2, foreground=FG, padding=(10, 5))
    style.map("TButton", background=[("active", "#333333"), ("disabled", PANEL)],
              foreground=[("disabled", "#666666")])
    style.configure("Small.TButton", background=PANEL_2, foreground=FG,
                    padding=(7, 3), font=(FONT, 8))
    style.map("Small.TButton", background=[("active", "#333333"), ("disabled", PANEL)],
              foreground=[("disabled", "#666666")])
    style.configure("Accent.TButton", background=ACCENT_DARK, foreground="#ffe2b0",
                    padding=(12, 6), font=(FONT, 9, "bold"))
    style.map("Accent.TButton", background=[("active", "#75582a"), ("disabled", "#333333")])
    style.configure("Danger.TButton", background="#4a2723", foreground="#f0c0b8")
    style.map("Danger.TButton", background=[("active", "#5e332e")])
    style.configure("Treeview", background="#111111", fieldbackground="#111111",
                    foreground=FG, rowheight=44, borderwidth=0)
    style.map("Treeview", background=[("selected", "#3b3325")],
              foreground=[("selected", "#ffe2b0")])
    style.configure("Treeview.Heading", background=PANEL_2, foreground=MUTED,
                    font=(FONT, 8, "bold"))
    style.configure("Queue.Treeview", background="#111111", fieldbackground="#111111",
                    foreground=FG, rowheight=24, borderwidth=0, font=(FONT, 9))
    style.map("Queue.Treeview", background=[("selected", "#3b3325")],
              foreground=[("selected", "#ffe2b0")])
    style.configure("Queue.Treeview.Heading", background=PANEL_2, foreground=MUTED,
                    font=(FONT, 8, "bold"))
    style.configure("TNotebook", background=BG, borderwidth=0)
    style.configure("TNotebook.Tab", background=PANEL, foreground=MUTED,
                    padding=(12, 6))
    style.map("TNotebook.Tab", background=[("selected", PANEL_2)],
              foreground=[("selected", ACCENT)])
    style.configure("TProgressbar", background=ACCENT, troughcolor=PANEL,
                    bordercolor=PANEL, lightcolor=ACCENT, darkcolor=ACCENT)
    style.configure("TCheckbutton", background=BG, foreground=FG)
    style.configure("Dock.TCheckbutton", background=PANEL, foreground=FG)
    style.configure("TRadiobutton", background=BG, foreground=FG)
    style.configure("TCombobox", fieldbackground=PANEL_2, background=PANEL_2,
                    foreground=FG, arrowcolor=FG)
    style.map("TCombobox",
              fieldbackground=[("readonly", PANEL_2), ("disabled", PANEL)],
              foreground=[("readonly", FG), ("disabled", MUTED)],
              selectbackground=[("readonly", PANEL_2)],
              selectforeground=[("readonly", FG)],
              background=[("readonly", PANEL_2)],
              arrowcolor=[("readonly", FG)])
    style.configure("TEntry", fieldbackground=PANEL_2, foreground=FG)
    style.map("TEntry",
              fieldbackground=[("focus", PANEL_2), ("active", PANEL_2)],
              foreground=[("focus", FG), ("active", FG)],
              selectbackground=[("focus", "#3b3325")],
              selectforeground=[("focus", "#ffe2b0")])
    style.configure("Library.TEntry", fieldbackground=PANEL_2, foreground=FG,
                    insertcolor=FG)
    style.configure("TSpinbox", fieldbackground=PANEL_2, foreground=FG)
    style.configure("TLabelframe", background=BG, foreground=MUTED,
                    bordercolor="#333333")
    style.configure("TLabelframe.Label", background=BG, foreground=MUTED,
                    font=(FONT, 8, "bold"))
    return style


def draw_aperture(canvas: tk.Canvas, x: float, y: float, radius: float,
                  color: str = ACCENT, blades: int = 6) -> None:
    """Draw a small aperture/lantern aperture mark programmatically."""
    import math
    canvas.create_oval(x - radius, y - radius, x + radius, y + radius,
                       outline=color, width=1.5)
    for i in range(blades):
        angle = math.radians(360.0 * i / blades + 12.0)
        canvas.create_line(x, y, x + math.cos(angle) * radius * 0.92,
                           y + math.sin(angle) * radius * 0.92,
                           fill=color, width=1.0)
