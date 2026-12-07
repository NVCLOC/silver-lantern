"""Launch the Silver Lantern Digital Darkroom desktop application."""

from __future__ import annotations

import tkinter as tk

from . import paths
from .engine import Bridge, EngineError
from .ui import DarkroomApp


def _create_root() -> tuple[tk.Tk, tuple | None]:
    try:
        from tkinterdnd2 import DND_FILES, TkinterDnD
        return TkinterDnD.Tk(), (TkinterDnD, DND_FILES)
    except Exception:
        return tk.Tk(), None


def main() -> int:
    paths.ensure_dirs()
    bridge = Bridge()
    try:
        bridge.ensure_built()
    except EngineError as exc:
        root = tk.Tk()
        root.withdraw()
        from tkinter import messagebox
        messagebox.showerror(
            "Silver Lantern engine",
            "The native engine bridge could not be built.\n\n"
            f"{exc}\n\n"
            "Install a C compiler (gcc/MinGW or Visual Studio Build Tools with the C++ workload) "
            "and start the darkroom again.",
        )
        root.destroy()
        return 2

    root, dnd = _create_root()
    DarkroomApp(root, bridge, dnd)
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
