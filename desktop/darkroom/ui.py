"""Tkinter desktop UI for the Silver Lantern Digital Darkroom.

The UI is a thin client: thumbnails, previews and final output all come from
the native engine bridge. Drag-and-drop is provided by a vendored TkDND build
on Windows and Linux; when that backend cannot load, the file pickers remain
available and the status bar says drag-and-drop is unavailable.
"""

from __future__ import annotations

import queue
import uuid
from pathlib import Path
from typing import Any

import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from . import engine as engine_mod
from . import paths
from . import processing
from .exif import format_aperture, format_focal, format_shutter
from .importers import ImporterRegistry, default_registry, expand_input_paths
from .jobs import Job, JobManager
from .model import (
    BLEND_MODES, MODE_SEQUENCE, MODE_SINGLE, Exposure, FilmSettings, Project,
    new_project,
)
from .profiles import ProfileCatalog

BG = "#161616"
PANEL = "#1f1f1f"
PANEL_2 = "#252525"
FG = "#d8d8d8"
MUTED = "#8d8d8d"
ACCENT = "#e0a84a"
DANGER = "#d06a5a"
OK = "#8fbf7f"

FILM_SLIDERS = (
    ("push_pull", "Push / pull", -3.0, 3.0, 0.1),
    ("grain_intensity", "Film grain", 0.0, 1.5, 0.01),
    ("halation_intensity", "Halation", 0.0, 1.5, 0.01),
    ("saturation", "Saturation", 0.25, 1.75, 0.01),
    ("contrast", "Contrast", 0.4, 1.6, 0.01),
    ("bloom", "Highlight bloom", 0.0, 0.6, 0.01),
)


class DarkroomApp:
    def __init__(self, root: tk.Tk, bridge: engine_mod.Bridge, dnd: tuple | None = None):
        self.root = root
        self.bridge = bridge
        self.dnd = dnd
        self.catalog = ProfileCatalog(bridge)
        self.registry: ImporterRegistry = default_registry(bridge)
        self.project: Project = Project.load()
        if not self.project.settings.profile:
            self.project.settings = FilmSettings.from_profile(self.catalog.first())
        self.project.settings = self.project.settings.validate()

        self._events: queue.Queue = queue.Queue()
        self.manager = JobManager(bridge, on_event=self._job_event)
        self._job_meta: dict[str, dict[str, Any]] = {}
        self._queued_cache: set[str] = set()
        self._thumbs: dict[str, tk.PhotoImage] = {}
        self._preview_photo: tk.PhotoImage | None = None
        self._preview_item: int | None = None
        self._preview_file: str = ""
        self._preview_inflight = False
        self._preview_pending = False
        self._preview_after: str | None = None
        self._save_after: str | None = None
        self._loading_settings = False
        self._buttons: list[ttk.Button] = []
        self.last_output = ""

        self._build_style()
        self._build_ui()
        self._bind_dnd()
        self._load_settings_controls()
        self._refresh_tree(self.project.selected)
        self._update_summary()
        self._update_info()
        self._set_busy(False)
        self.root.after(100, self._drain_events)
        self.root.after(250, self._ensure_caches)
        self.root.protocol("WM_DELETE_WINDOW", self.close)

    # ------------------------------------------------------------------ UI
    def _build_style(self) -> None:
        style = ttk.Style(self.root)
        try:
            style.theme_use("clam")
        except tk.TclError:
            pass
        style.configure(".", background=BG, foreground=FG, fieldbackground=PANEL_2,
                        troughcolor=PANEL, bordercolor="#3a3a3a", lightcolor=PANEL,
                        darkcolor=PANEL)
        style.configure("TFrame", background=BG)
        style.configure("Panel.TFrame", background=PANEL)
        style.configure("TLabel", background=BG, foreground=FG)
        style.configure("Muted.TLabel", background=BG, foreground=MUTED)
        style.configure("Panel.TLabel", background=PANEL, foreground=FG)
        style.configure("Accent.TLabel", background=BG, foreground=ACCENT,
                        font=("Segoe UI", 10, "bold"))
        style.configure("Title.TLabel", background=BG, foreground=FG,
                        font=("Segoe UI", 16, "bold"))
        style.configure("Subtitle.TLabel", background=BG, foreground=MUTED,
                        font=("Segoe UI", 9))
        style.configure("TButton", background=PANEL_2, foreground=FG, padding=(10, 5))
        style.map("TButton", background=[("active", "#333333"), ("disabled", PANEL)],
                  foreground=[("disabled", "#666666")])
        style.configure("Accent.TButton", background="#5a4320", foreground="#ffe2b0",
                        padding=(12, 6), font=("Segoe UI", 9, "bold"))
        style.map("Accent.TButton", background=[("active", "#75582a"), ("disabled", "#333333")])
        style.configure("Danger.TButton", background="#4a2723", foreground="#f0c0b8")
        style.map("Danger.TButton", background=[("active", "#5e332e")])
        style.configure("Treeview", background="#111111", fieldbackground="#111111",
                        foreground=FG, rowheight=44, borderwidth=0)
        style.map("Treeview", background=[("selected", "#3b3325")],
                  foreground=[("selected", "#ffe2b0")])
        style.configure("Treeview.Heading", background=PANEL_2, foreground=MUTED,
                        font=("Segoe UI", 8, "bold"))
        style.configure("TNotebook", background=BG, borderwidth=0)
        style.configure("TNotebook.Tab", background=PANEL, foreground=MUTED,
                        padding=(12, 6))
        style.map("TNotebook.Tab", background=[("selected", PANEL_2)],
                  foreground=[("selected", ACCENT)])
        style.configure("TProgressbar", background=ACCENT, troughcolor=PANEL,
                        bordercolor=PANEL, lightcolor=ACCENT, darkcolor=ACCENT)
        style.configure("TCheckbutton", background=BG, foreground=FG)
        style.configure("TRadiobutton", background=BG, foreground=FG)
        style.configure("TCombobox", fieldbackground=PANEL_2, background=PANEL_2,
                        foreground=FG, arrowcolor=FG)
        style.configure("TEntry", fieldbackground=PANEL_2, foreground=FG)
        style.configure("TSpinbox", fieldbackground=PANEL_2, foreground=FG)
        style.configure("TLabelframe", background=BG, foreground=MUTED,
                        bordercolor="#333333")
        style.configure("TLabelframe.Label", background=BG, foreground=MUTED,
                        font=("Segoe UI", 8, "bold"))

    def _build_ui(self) -> None:
        self.root.title("Silver Lantern â€” Digital Darkroom")
        self.root.geometry("1320x850")
        self.root.minsize(1040, 700)
        self.root.configure(background=BG)

        header = ttk.Frame(self.root, padding=(14, 10, 14, 6))
        header.pack(fill=tk.X)
        ttk.Label(header, text="SILVER LANTERN", style="Title.TLabel").pack(side=tk.LEFT)
        ttk.Label(header, text="  /  DIGITAL DARKROOM", style="Accent.TLabel").pack(side=tk.LEFT)
        ttk.Label(header, text="Host-side film development Â· non-destructive Â· engine-backed",
                  style="Subtitle.TLabel").pack(side=tk.LEFT, padx=(18, 0))
        for text, command in (
            ("Add files", self.choose_files),
            ("Add folder", self.choose_folder),
            ("New sequence", self.new_sequence),
        ):
            b = ttk.Button(header, text=text, command=command)
            b.pack(side=tk.RIGHT, padx=(6, 0))
            self._buttons.append(b)

        paned = ttk.Panedwindow(self.root, orient=tk.HORIZONTAL)
        paned.pack(fill=tk.BOTH, expand=True, padx=10, pady=(4, 6))
        self.paned = paned

        left = ttk.Frame(paned, padding=(0, 0, 8, 0))
        center = ttk.Frame(paned, padding=0)
        right = ttk.Frame(paned, padding=(8, 0, 0, 0))
        paned.add(left, weight=1)
        paned.add(center, weight=3)
        paned.add(right, weight=1)

        self._build_left(left)
        self._build_center(center)
        self._build_right(right)

        footer = ttk.Frame(self.root, padding=(14, 4, 14, 8))
        footer.pack(fill=tk.X)
        self.status_var = tk.StringVar(value="Drop CR2 files or folders to begin.")
        self.stage_var = tk.StringVar(value="idle")
        ttk.Label(footer, textvariable=self.status_var, style="Muted.TLabel").pack(side=tk.LEFT, fill=tk.X, expand=True)
        ttk.Label(footer, textvariable=self.stage_var, style="Muted.TLabel").pack(side=tk.RIGHT)
        self.root.after(80, self._place_sashes)

    def _place_sashes(self) -> None:
        try:
            width = self.paned.winfo_width()
            if width < 900:
                return
            left = min(470, max(360, width // 3))
            self.paned.sashpos(0, left)
            self.paned.sashpos(1, max(left + 360, width - 350))
        except tk.TclError:
            pass

    def _build_left(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.rowconfigure(1, weight=1)
        ttk.Label(parent, text="EXPOSURES", style="Accent.TLabel").grid(row=0, column=0, sticky="w", pady=(0, 6))

        wrap = ttk.Frame(parent)
        wrap.grid(row=1, column=0, sticky="nsew")
        wrap.columnconfigure(0, weight=1)
        wrap.rowconfigure(0, weight=1)
        self.tree = ttk.Treeview(
            wrap, columns=("file", "time", "shutter", "iso", "state"),
            show="tree headings", selectmode="browse", height=16,
        )
        self.tree.heading("#0", text="")
        self.tree.column("#0", width=64, minwidth=64, stretch=False)
        for col, label, width in (
            ("file", "FILE", 132), ("time", "CAPTURED", 108),
            ("shutter", "SHUTTER", 66), ("iso", "ISO", 42), ("state", "STATE", 70),
        ):
            self.tree.heading(col, text=label)
            self.tree.column(col, width=width, minwidth=40, stretch=(col in ("file", "time")))
        self.tree.grid(row=0, column=0, sticky="nsew")
        sb = ttk.Scrollbar(wrap, orient=tk.VERTICAL, command=self.tree.yview)
        sb.grid(row=0, column=1, sticky="ns")
        self.tree.configure(yscrollcommand=sb.set)
        self.tree.tag_configure("rejected", foreground="#6f6f6f")
        self.tree.tag_configure("error", foreground=DANGER)
        self.tree.bind("<<TreeviewSelect>>", self._on_select)
        self.tree.bind("<Delete>", lambda _e: self.toggle_reject())
        self.tree.bind("<Double-1>", lambda _e: self.preview())

        buttons = ttk.Frame(parent)
        buttons.grid(row=2, column=0, sticky="ew", pady=(8, 4))
        ttk.Button(buttons, text="Reject / restore", command=self.toggle_reject).pack(side=tk.LEFT)
        ttk.Button(buttons, text="Inspect", command=self.preview).pack(side=tk.LEFT, padx=(6, 0))
        self.summary_var = tk.StringVar(value="No exposures")
        ttk.Label(parent, textvariable=self.summary_var, style="Muted.TLabel",
                  wraplength=330, justify=tk.LEFT).grid(row=3, column=0, sticky="w", pady=(6, 0))
        ttk.Label(
            parent,
            text="Originals are read-only. Rejections and film settings are kept in a sidecar.",
            style="Muted.TLabel", wraplength=330, justify=tk.LEFT,
        ).grid(row=4, column=0, sticky="w", pady=(4, 0))

    def _build_center(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.rowconfigure(0, weight=1)
        self.canvas = tk.Canvas(parent, background="#0b0b0b", highlightthickness=2,
                                highlightbackground="#2c2c2c", highlightcolor=ACCENT)
        self.canvas.grid(row=0, column=0, sticky="nsew")
        self.canvas.bind("<Configure>", lambda _e: self._center_preview())
        self._preview_item = self.canvas.create_text(
            10, 10, anchor="nw", fill=MUTED, font=("Segoe UI", 11),
            text="Drop a CR2 exposure sequence here\nor use Add files / Add folder",
        )

        self.info_var = tk.StringVar(value="")
        info = ttk.Label(parent, textvariable=self.info_var, style="Muted.TLabel",
                         justify=tk.LEFT, wraplength=760)
        info.grid(row=1, column=0, sticky="ew", pady=(8, 4))

        progress_row = ttk.Frame(parent)
        progress_row.grid(row=2, column=0, sticky="ew", pady=(4, 6))
        progress_row.columnconfigure(0, weight=1)
        self.progress = ttk.Progressbar(progress_row, mode="determinate", maximum=100)
        self.progress.grid(row=0, column=0, sticky="ew")
        self.progress_label = ttk.Label(progress_row, text="idle", style="Muted.TLabel", width=24,
                                        anchor=tk.E)
        self.progress_label.grid(row=0, column=1, padx=(8, 0))

        actions = ttk.Frame(parent)
        actions.grid(row=3, column=0, sticky="ew")
        self.preview_button = ttk.Button(actions, text="Preview", command=self.preview)
        self.preview_button.pack(side=tk.LEFT)
        self.export_button = ttk.Button(actions, text="Develop & Exportâ€¦", style="Accent.TButton",
                                        command=self.export)
        self.export_button.pack(side=tk.LEFT, padx=(8, 0))
        self.cancel_button = ttk.Button(actions, text="Cancel job", style="Danger.TButton",
                                        command=self.cancel_job, state=tk.DISABLED)
        self.cancel_button.pack(side=tk.LEFT, padx=(8, 0))
        self._buttons.extend([self.preview_button, self.export_button])
        self.output_var = tk.StringVar(value="")
        ttk.Label(actions, textvariable=self.output_var, style="Muted.TLabel").pack(side=tk.RIGHT)

    def _build_right(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.rowconfigure(0, weight=1)
        nb = ttk.Notebook(parent)
        nb.grid(row=0, column=0, sticky="nsew")

        film = ttk.Frame(nb, padding=10)
        seq = ttk.Frame(nb, padding=10)
        mods = ttk.Frame(nb, padding=10)
        nb.add(film, text="Film")
        nb.add(seq, text="Sequence")
        nb.add(mods, text="Modules")

        film.columnconfigure(0, weight=1)
        ttk.Label(film, text="Film recipe", style="Accent.TLabel").grid(row=0, column=0, sticky="w")
        self._profile_label_to_file: dict[str, str] = {}
        profile_labels: list[str] = []
        for filename in self.catalog.filenames():
            try:
                p = self.catalog.get(filename)
                label, actual = p.label, filename
            except Exception:
                label, actual = filename, filename
            self._profile_label_to_file[label] = actual
            profile_labels.append(label)
        current = self.catalog.first()
        try:
            if (paths.profiles_dir() / self.project.settings.profile).is_file():
                current = self.catalog.get(self.project.settings.profile)
        except Exception:
            pass
        self.profile_var = tk.StringVar(value=current.label)
        self.profile_box = ttk.Combobox(film, textvariable=self.profile_var, values=profile_labels,
                                        state="readonly")
        self.profile_box.grid(row=1, column=0, sticky="ew", pady=(4, 6))
        self.profile_box.bind("<<ComboboxSelected>>", lambda _e: self._apply_profile())

        self._scale_vars: dict[str, tk.DoubleVar] = {}
        self._scale_value_vars: dict[str, tk.StringVar] = {}
        row = 2
        for key, label, lo, hi, step in FILM_SLIDERS:
            ttk.Label(film, text=label, style="Muted.TLabel").grid(row=row, column=0, sticky="w", pady=(6, 0))
            row += 1
            line = ttk.Frame(film)
            line.grid(row=row, column=0, sticky="ew")
            line.columnconfigure(0, weight=1)
            var = tk.DoubleVar(value=0.0)
            value_var = tk.StringVar(value="0.00")
            scale = ttk.Scale(line, from_=lo, to=hi, orient=tk.HORIZONTAL, variable=var,
                              command=lambda v, k=key: self._on_scale(k, v))
            scale.grid(row=0, column=0, sticky="ew")
            ttk.Label(line, textvariable=value_var, style="Muted.TLabel", width=7,
                      anchor=tk.E).grid(row=0, column=1, padx=(6, 0))
            self._scale_vars[key] = var
            self._scale_value_vars[key] = value_var
            setattr(self, f"_scale_{key}", scale)
            row += 1

        reset = ttk.Button(film, text="Reset to profile", command=self._apply_profile)
        reset.grid(row=row, column=0, sticky="w", pady=(10, 0))
        self._buttons.append(reset)
        ttk.Label(
            film,
            text="Overrides are applied by the engine at render time. The CR2 file is never modified.",
            style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
        ).grid(row=row + 1, column=0, sticky="w", pady=(8, 0))

        # Sequence tab
        seq.columnconfigure(0, weight=1)
        ttk.Label(seq, text="Sequence development", style="Accent.TLabel").grid(row=0, column=0, sticky="w")
        self.mode_var = tk.StringVar(value=self.project.settings.mode)
        ttk.Radiobutton(seq, text="Selected exposure only", variable=self.mode_var,
                        value=MODE_SINGLE, command=self._on_mode).grid(row=1, column=0, sticky="w", pady=(6, 0))
        ttk.Radiobutton(seq, text="All accepted exposures", variable=self.mode_var,
                        value=MODE_SEQUENCE, command=self._on_mode).grid(row=2, column=0, sticky="w")

        ttk.Label(seq, text="Existing engine blend", style="Muted.TLabel").grid(row=3, column=0, sticky="w", pady=(12, 0))
        self.blend_var = tk.StringVar(value=self.project.settings.blend)
        self.blend_box = ttk.Combobox(seq, textvariable=self.blend_var, values=list(BLEND_MODES),
                                      state="readonly")
        self.blend_box.grid(row=4, column=0, sticky="ew")
        self.blend_box.bind("<<ComboboxSelected>>", lambda _e: self._on_blend())

        ttk.Label(seq, text="Weighted blend weight", style="Muted.TLabel").grid(row=5, column=0, sticky="w", pady=(8, 0))
        self.weight_var = tk.DoubleVar(value=self.project.settings.weight)
        self.weight_scale = ttk.Scale(seq, from_=0.0, to=1.0, orient=tk.HORIZONTAL,
                                      variable=self.weight_var,
                                      command=lambda v: self._on_weight(v))
        self.weight_scale.grid(row=6, column=0, sticky="ew")

        ttk.Label(seq, text="Output format", style="Muted.TLabel").grid(row=7, column=0, sticky="w", pady=(12, 0))
        self.format_var = tk.StringVar(value=self.project.settings.format.upper())
        self.format_box = ttk.Combobox(seq, textvariable=self.format_var, values=("JPEG", "TIFF"),
                                       state="readonly")
        self.format_box.grid(row=8, column=0, sticky="ew")
        self.format_box.bind("<<ComboboxSelected>>", lambda _e: self._on_format())

        ttk.Label(seq, text="JPEG quality", style="Muted.TLabel").grid(row=9, column=0, sticky="w", pady=(8, 0))
        self.quality_var = tk.IntVar(value=self.project.settings.quality)
        self.quality_spin = ttk.Spinbox(seq, from_=1, to=100, textvariable=self.quality_var,
                                        command=self._on_quality)
        self.quality_spin.grid(row=10, column=0, sticky="w")
        self.quality_spin.bind("<FocusOut>", lambda _e: self._on_quality())
        ttk.Label(
            seq,
            text="Blend modes are the engine's existing linear-light exposure compositor. "
                 "Alignment and fusion are not applied.",
            style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
        ).grid(row=11, column=0, sticky="w", pady=(12, 0))

        # Modules tab
        mods.columnconfigure(0, weight=1)
        ttk.Label(mods, text="Processing modules", style="Accent.TLabel").grid(row=0, column=0, sticky="w")
        ttk.Label(
            mods,
            text="The pipeline exposes contracts for upcoming stages. Unavailable stages are skipped and reported; "
                 "they are never simulated.",
            style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
        ).grid(row=1, column=0, sticky="w", pady=(4, 8))
        r = 2
        for item in processing.describe():
            state = "AVAILABLE" if item["available"] else "UNAVAILABLE"
            color = OK if item["available"] else DANGER
            tk.Label(mods, text=item["label"], background=BG, foreground=FG,
                     anchor="w", font=("Segoe UI", 9, "bold")).grid(row=r, column=0, sticky="ew")
            r += 1
            tk.Label(mods, text=state, background=BG, foreground=color,
                     anchor="w", font=("Segoe UI", 8, "bold")).grid(row=r, column=0, sticky="ew")
            r += 1
            tk.Label(mods, text=item["reason"], background=BG, foreground=MUTED,
                     anchor="w", justify=tk.LEFT, wraplength=300).grid(row=r, column=0, sticky="ew", pady=(0, 8))
            r += 1

        ttk.Label(mods, text="Importers", style="Accent.TLabel").grid(row=r, column=0, sticky="w", pady=(8, 2))
        r += 1
        for item in self.registry.describe():
            state = "AVAILABLE" if item["available"] else "UNAVAILABLE"
            color = OK if item["available"] else DANGER
            tk.Label(mods, text=f"{item['label']}  [{', '.join(item['extensions'])}]",
                     background=BG, foreground=FG, anchor="w",
                     justify=tk.LEFT, wraplength=300).grid(row=r, column=0, sticky="ew")
            r += 1
            tk.Label(mods, text=state if item["available"] else f"UNAVAILABLE â€” {item['reason']}",
                     background=BG, foreground=color, anchor="w",
                     justify=tk.LEFT, wraplength=300,
                     font=("Segoe UI", 8, "bold")).grid(row=r, column=0, sticky="ew", pady=(0, 6))
            r += 1

    # --------------------------------------------------------------- DnD
    def _bind_dnd(self) -> None:
        if not self.dnd:
            self.status_var.set("Drag-and-drop backend unavailable; use Add files / Add folder.")
            return
        _module, dnd_files = self.dnd
        for widget in (self.root, self.canvas, self.tree):
            try:
                widget.drop_target_register(dnd_files)
                widget.dnd_bind("<<Drop>>", self._on_drop)
                widget.dnd_bind("<<DropEnter>>", self._on_drop_enter)
                widget.dnd_bind("<<DropLeave>>", self._on_drop_leave)
            except tk.TclError:
                continue

    def _on_drop_enter(self, event):
        self.canvas.configure(highlightbackground=ACCENT)
        return getattr(event, "action", None)

    def _on_drop_leave(self, event):
        self.canvas.configure(highlightbackground="#2c2c2c")
        return getattr(event, "action", None)

    def _on_drop(self, event):
        self.canvas.configure(highlightbackground="#2c2c2c")
        try:
            items = self.root.tk.splitlist(event.data)
        except tk.TclError:
            items = [event.data]
        self.import_paths([Path(p) for p in items])
        return getattr(event, "action", None)

    # ------------------------------------------------------------- actions
    def choose_files(self) -> None:
        files = filedialog.askopenfilenames(
            title="Add CR2 exposures",
            filetypes=(("Canon RAW", "*.CR2 *.cr2"), ("All files", "*.*")),
        )
        if files:
            self.import_paths([Path(f) for f in files])

    def choose_folder(self) -> None:
        folder = filedialog.askdirectory(title="Add a folder of CR2 exposures")
        if folder:
            self.import_paths([Path(folder)])

    def new_sequence(self) -> None:
        if self.manager.busy():
            messagebox.showinfo("Darkroom", "Wait for the current job to finish or cancel it first.")
            return
        if self.project.exposures and not messagebox.askyesno(
            "New sequence", "Clear the current exposure list? Originals and sidecar history are not deleted."
        ):
            return
        first = self.catalog.first()
        self.project = new_project(first)
        self.project.sidecar = paths.sessions_dir() / "session.json"
        self.project.save()
        self._thumbs.clear()
        self._queued_cache.clear()
        self._refresh_tree()
        self._load_settings_controls()
        self._update_summary()
        self._update_info()
        self._show_placeholder("New sequence. Drop CR2 exposures to begin.")
        self.status_var.set("New sequence ready.")

    def import_paths(self, items: list[Path]) -> None:
        candidates = expand_input_paths(items, [".cr2", ".CR2"])
        # Surface reserved-format attempts rather than silently ignoring them.
        for item in items:
            if item.is_file() and item.suffix.lower() == ".sln":
                importer = self.registry.for_path(item)
                if importer is not None and not importer.availability.available:
                    messagebox.showinfo("Import unavailable", importer.availability.reason)
        if not candidates:
            self.status_var.set("No CR2 files found in the dropped selection.")
            return
        added = 0
        errors: list[str] = []
        for path in candidates:
            importer = self.registry.for_path(path)
            if importer is None:
                errors.append(f"{path.name}: no importer")
                continue
            if not importer.availability.available:
                errors.append(f"{path.name}: {importer.availability.reason}")
                continue
            try:
                imported = importer.probe(path)
            except Exception as exc:  # importer reports a user-facing reason
                errors.append(f"{path.name}: {exc}")
                continue
            self.project.add(imported)
            added += 1
        self.project.sort()
        if not self.project.selected and self.project.exposures:
            self.project.selected = self.project.exposures[0].fingerprint
        if added and self.project.name == "Untitled sequence":
            self.project.name = Path(candidates[0]).parent.name or "Sequence"
        self.project.save()
        self._refresh_tree(self.project.selected)
        self._update_summary()
        if self.project.selected:
            self._on_select()
        self._ensure_caches()
        if errors:
            self.status_var.set(f"Added {added} exposure(s); {len(errors)} skipped. " + errors[0])
        else:
            self.status_var.set(f"Added {added} exposure(s). Preparing preview cachesâ€¦")

    def toggle_reject(self) -> None:
        e = self.project.toggle_reject()
        if e is None:
            return
        self.project.save()
        self._refresh_tree(e.fingerprint)
        self._update_summary()
        self._update_info()
        state = "rejected" if e.rejected else "accepted"
        self.status_var.set(f"{e.filename}: {state}.")
        self._schedule_preview()

    def _on_select(self, _event=None) -> None:
        sel = self.tree.selection()
        if not sel:
            return
        item = sel[0]
        e = self._exposure_for_iid(item)
        if e is None:
            return
        self.project.selected = e.fingerprint
        self._update_info()
        self._save_settings_soon()
        self._schedule_preview()

    def _exposure_for_iid(self, iid: str) -> Exposure | None:
        path = iid
        for e in self.project.exposures:
            if str(e.path) == path:
                return e
        return None

    # ------------------------------------------------------------ settings
    def _load_settings_controls(self) -> None:
        self._loading_settings = True
        try:
            s = self.project.settings
            try:
                profile = self.catalog.get(s.profile)
            except Exception:
                profile = self.catalog.first()
                s.profile = profile.filename
            self.profile_var.set(profile.label)
            for key, *_ in FILM_SLIDERS:
                value = float(getattr(s, key))
                self._scale_vars[key].set(value)
                self._scale_value_vars[key].set(f"{value:.2f}")
            self.mode_var.set(s.mode)
            self.blend_var.set(s.blend)
            self.weight_var.set(s.weight)
            self.format_var.set(s.format.upper())
            self.quality_var.set(int(s.quality))
            self._sync_mode_state()
        finally:
            self._loading_settings = False

    def _apply_profile(self) -> None:
        filename = self._profile_label_to_file.get(self.profile_var.get())
        if not filename:
            return
        try:
            profile = self.catalog.get(filename)
        except Exception as exc:
            messagebox.showerror("Film profile", str(exc))
            return
        old = self.project.settings
        new = FilmSettings.from_profile(profile)
        new.mode, new.blend, new.weight = old.mode, old.blend, old.weight
        new.format, new.quality = old.format, old.quality
        self.project.settings = new.validate()
        self._load_settings_controls()
        self._save_settings_soon()
        self._schedule_preview()

    def _on_scale(self, key: str, value: str) -> None:
        if self._loading_settings:
            return
        try:
            f = float(value)
        except ValueError:
            return
        setattr(self.project.settings, key, f)
        self._scale_value_vars[key].set(f"{f:.2f}")
        self._save_settings_soon()
        self._schedule_preview()

    def _on_mode(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.mode = self.mode_var.get()
        self._sync_mode_state()
        self._save_settings_soon()
        self._schedule_preview()

    def _on_blend(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.blend = self.blend_var.get()
        self._sync_mode_state()
        self._save_settings_soon()
        self._schedule_preview()

    def _on_weight(self, value: str) -> None:
        if self._loading_settings:
            return
        try:
            self.project.settings.weight = float(value)
        except ValueError:
            return
        self._save_settings_soon()
        if self.project.settings.blend == "weighted":
            self._schedule_preview()

    def _on_format(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.format = "tiff" if self.format_var.get().upper() == "TIFF" else "jpeg"
        self._save_settings_soon()

    def _on_quality(self) -> None:
        if self._loading_settings:
            return
        try:
            self.project.settings.quality = int(self.quality_var.get())
        except (ValueError, tk.TclError):
            return
        self.project.settings = self.project.settings.validate()
        self.quality_var.set(self.project.settings.quality)
        self._save_settings_soon()

    def _sync_mode_state(self) -> None:
        sequence = self.project.settings.mode == MODE_SEQUENCE
        self.blend_box.configure(state="readonly" if sequence else tk.DISABLED)
        self.weight_scale.configure(state=tk.NORMAL if (sequence and self.project.settings.blend == "weighted") else tk.DISABLED)

    def _save_settings_soon(self) -> None:
        if self._save_after:
            try:
                self.root.after_cancel(self._save_after)
            except tk.TclError:
                pass
        self._save_after = self.root.after(500, self._save_settings)

    def _save_settings(self) -> None:
        self._save_after = None
        try:
            self.project.settings = self.project.settings.validate()
            self.project.save()
        except OSError as exc:
            self.status_var.set(f"Could not save session: {exc}")

    # ------------------------------------------------------------- caches
    def _cache_paths(self, e: Exposure) -> tuple[Path, Path, Path]:
        return paths.ppm_paths_for(e.path)

    def _cache_valid(self, e: Exposure, cache: Path) -> bool:
        try:
            return cache.is_file() and cache.stat().st_size > 0 and cache.stat().st_mtime >= e.path.stat().st_mtime
        except OSError:
            return False

    def _ensure_caches(self) -> None:
        queued = 0
        for e in self.project.exposures:
            cache, thumb, _ = self._cache_paths(e)
            if self._cache_valid(e, cache):
                e.cache_path = str(cache)
                e.status = "ready"
                if thumb.is_file():
                    self._load_thumb(e, thumb)
                elif e.fingerprint not in self._queued_cache:
                    self._make_thumb(e)
            elif e.fingerprint not in self._queued_cache:
                e.cache_path = ""
                e.status = "pending"
                job = self.manager.submit(
                    "cache", f"Preparing {e.filename}",
                    self.bridge.cache_args(e.path, cache, 1200, 900),
                    cleanup=[Path(str(cache) + ".part")],
                )
                self._job_meta[job.id] = {"kind": "cache", "fingerprint": e.fingerprint,
                                          "cache": str(cache), "thumb": str(thumb)}
                self._queued_cache.add(e.fingerprint)
                queued += 1
        self._refresh_tree(self.project.selected)
        self._update_summary()
        if queued:
            self._set_busy(True)
            self.status_var.set(f"Preparing {queued} preview cache(s)â€¦")

    def _make_thumb(self, e: Exposure) -> None:
        cache, thumb, _ = self._cache_paths(e)
        if not cache.is_file():
            return
        try:
            if not thumb.is_file() or thumb.stat().st_mtime < cache.stat().st_mtime:
                self.bridge.thumb(cache, thumb, 84, 56)
        except engine_mod.EngineError:
            return
        self._load_thumb(e, thumb)

    def _load_thumb(self, e: Exposure, thumb: Path) -> None:
        try:
            photo = tk.PhotoImage(file=str(thumb))
        except tk.TclError:
            return
        self._thumbs[e.fingerprint] = photo
        e.thumb_path = str(thumb)
        self._refresh_tree(self.project.selected)

    def _update_summary(self) -> None:
        n = len(self.project.exposures)
        accepted = len(self.project.accepted())
        if not n:
            self.summary_var.set("No exposures")
            return
        self.summary_var.set(
            f"{self.project.name}\n{n} exposure(s) Â· {accepted} accepted Â· "
            f"{n - accepted} rejected\nFolder: {self.project.exposures[0].path.parent}"
        )

    def _update_info(self) -> None:
        e = self.project.selected_exposure()
        if e is None:
            self.info_var.set("")
            return
        x = e.exif
        eng = e.engine
        lines = [
            f"{e.filename}   {'REJECTED' if e.rejected else 'accepted'}   [{e.status}]",
            f"Captured {e.captured_display}   Â·   {format_shutter(x.get('exposure_seconds'))}   Â·   "
            f"{format_aperture(x.get('fnumber'))}   Â·   ISO {x.get('iso') or '-'}   Â·   "
            f"{format_focal(x.get('focal_mm'))}",
            f"Camera {x.get('model') or eng.get('model') or '-'}   Â·   RAW {eng.get('raw_width', '?')}x"
            f"{eng.get('raw_height', '?')} @ {eng.get('bits', '?')} bit   Â·   "
            f"developed {eng.get('output_width', '?')}x{eng.get('output_height', '?')}",
        ]
        if e.error:
            lines.append(f"Error: {e.error}")
        self.info_var.set("\n".join(lines))

    def _show_placeholder(self, text: str) -> None:
        self.canvas.delete("all")
        self._preview_item = self.canvas.create_text(
            10, 10, anchor="nw", fill=MUTED, font=("Segoe UI", 11), text=text
        )
        self._preview_photo = None
        self._preview_file = ""

    # ------------------------------------------------------------ preview
    def _schedule_preview(self) -> None:
        if self._preview_after:
            try:
                self.root.after_cancel(self._preview_after)
            except tk.TclError:
                pass
        self._preview_after = self.root.after(550, self.preview)

    def _preview_bounds(self) -> tuple[int, int]:
        raw_w = self.canvas.winfo_width()
        raw_h = self.canvas.winfo_height()
        if raw_w < 300 or raw_h < 220:
            return 1180, 820
        return min(1400, max(360, raw_w - 18)), min(1000, max(240, raw_h - 18))

    def preview(self) -> None:
        if self._preview_inflight:
            self._preview_pending = True
            return
        active = self.project.active()
        if not active:
            if self.project.settings.mode == MODE_SINGLE and self.project.selected_exposure() is not None:
                self._show_placeholder("Selected exposure is rejected.\nRestore it to develop, or choose another frame.")
            else:
                self._show_placeholder("No accepted exposures. Add CR2 files or restore a rejected frame.")
            return
        missing = [e for e in active if not e.cache_path or not Path(e.cache_path).is_file()]
        if missing:
            self._ensure_caches()
            self._preview_pending = True
            self.status_var.set("Waiting for preview cachesâ€¦")
            return

        try:
            profile = self.catalog.get(self.project.settings.profile)
        except Exception as exc:
            messagebox.showerror("Film profile", str(exc))
            return
        max_w, max_h = self._preview_bounds()
        out = paths.cache_dir() / f"preview-{self.project.seed():08x}-{self.project.settings.mode}.ppm"
        blend = "single" if self.project.settings.mode == MODE_SINGLE else self.project.settings.blend
        args = self.bridge.preview_args(
            [e.cache_path for e in active], out, profile.path, blend,
            self.project.settings.weight, self.project.seed(), max_w, max_h,
            self.project.settings.overrides(),
        )
        job = self.manager.submit("preview", "Rendering preview", args,
                                  cleanup=[Path(str(out) + ".part")])
        self._job_meta[job.id] = {"kind": "preview", "preview_out": str(out)}
        self._preview_inflight = True
        self._preview_pending = False
        self._set_busy(True)
        self.status_var.set(
            f"Rendering preview from {len(active)} exposure(s) "
            f"with {profile.name}."
        )

    def _show_preview_file(self, path: str | Path) -> None:
        try:
            photo = tk.PhotoImage(file=str(path))
        except tk.TclError as exc:
            self.status_var.set(f"Cannot display preview: {exc}")
            return
        self._preview_photo = photo
        self._preview_file = str(path)
        self.canvas.delete("all")
        self._preview_item = self.canvas.create_image(0, 0, anchor=tk.NW, image=photo)
        self._center_preview()

    def _center_preview(self) -> None:
        if self._preview_photo is None or self._preview_item is None:
            return
        cw = max(1, self.canvas.winfo_width())
        ch = max(1, self.canvas.winfo_height())
        x = max(0, (cw - self._preview_photo.width()) // 2)
        y = max(0, (ch - self._preview_photo.height()) // 2)
        self.canvas.coords(self._preview_item, x, y)

    # ------------------------------------------------------------- export
    def export(self) -> None:
        active = self.project.active()
        if not active:
            messagebox.showinfo("Develop", "No accepted exposures are selected for development.")
            return
        s = self.project.settings
        ext = ".tif" if s.format == "tiff" else ".jpg"
        first = active[0]
        default = f"{first.path.stem}_{Path(s.profile).stem}{ext}"
        path = filedialog.asksaveasfilename(
            title="Develop and export",
            defaultextension=ext,
            initialdir=str(first.path.parent),
            initialfile=default,
            filetypes=(("TIFF image", "*.tif *.tiff"), ("JPEG image", "*.jpg *.jpeg")),
        )
        if not path:
            return
        out = Path(path)
        if out.suffix.lower() not in (".jpg", ".jpeg", ".tif", ".tiff"):
            out = out.with_suffix(ext)
        if out.exists() and not messagebox.askyesno("Overwrite", f"{out.name} already exists. Replace it?"):
            return
        try:
            profile = self.catalog.get(s.profile)
        except Exception as exc:
            messagebox.showerror("Film profile", str(exc))
            return
        self._preview_pending = False
        if self._preview_after:
            try:
                self.root.after_cancel(self._preview_after)
            except tk.TclError:
                pass
            self._preview_after = None
        job_id = uuid.uuid4().hex[:12]
        preview_out = paths.cache_dir() / f"output-{job_id}.ppm"
        blend = "single" if s.mode == MODE_SINGLE else s.blend
        pmax_w, pmax_h = self._preview_bounds()
        args = self.bridge.develop_args(
            [e.path for e in active], out, s.format, s.quality, profile.path,
            blend, s.weight, self.project.seed(), preview_out, pmax_w, pmax_h,
            s.overrides(),
        )
        job = self.manager.submit(
            "develop", f"Developing {len(active)} exposure(s)", args,
            cleanup=[Path(str(out) + ".part"), Path(str(preview_out) + ".part")],
        )
        self._job_meta[job.id] = {
            "kind": "develop", "output": str(out), "preview_out": str(preview_out),
            "format": s.format, "count": len(active),
        }
        self._set_busy(True)
        self.status_var.set(f"Developing {len(active)} exposure(s) with {profile.name} â†’ {out}")
        self.stage_var.set("develop")

    def cancel_job(self) -> None:
        if self.manager.cancel_current():
            self.status_var.set("Cancelling job â€” partial output will be removedâ€¦")
            self.stage_var.set("cancelling")
        else:
            self.status_var.set("No active job.")

    # --------------------------------------------------------------- jobs
    def _job_event(self, job: Job) -> None:
        self._events.put(job)

    def _drain_events(self) -> None:
        try:
            while True:
                job = self._events.get_nowait()
                self._handle_job(job)
        except queue.Empty:
            pass
        self.root.after(100, self._drain_events)

    def _handle_job(self, job: Job) -> None:
        if job.status == "running":
            self.progress["value"] = job.progress * 100.0
            self.progress_label.configure(text=f"{job.progress * 100:0.0f}%  {job.stage}")
            self.stage_var.set(job.stage or "working")
            return
        if job.status == "queued":
            self.stage_var.set("queued")
            return

        meta = self._job_meta.pop(job.id, {})
        kind = meta.get("kind") or job.kind
        self.progress["value"] = 100.0 if job.status == "done" else 0.0
        self.progress_label.configure(
            text="done" if job.status == "done" else job.status
        )
        self._preview_inflight = False

        if kind == "cache":
            self._queued_cache.discard(meta.get("fingerprint", ""))
            e = self.project.get(meta.get("fingerprint", ""))
            if job.status == "done" and e is not None:
                e.cache_path = meta.get("cache", "")
                e.status = "ready"
                e.error = ""
                self._make_thumb(e)
                self._refresh_tree(self.project.selected)
                self._update_summary()
                if self._preview_pending and self.project.ready:
                    self._preview_pending = False
                    self.root.after(50, self.preview)
            elif job.status == "failed" and e is not None:
                e.status = "error"
                e.error = job.error
                self._refresh_tree(self.project.selected)
                self.status_var.set(f"Cache failed for {e.filename}: {job.error}")
            elif job.status == "cancelled" and e is not None:
                e.status = "pending"
        elif kind == "preview":
            if job.status == "done":
                self._show_preview_file(meta.get("preview_out", ""))
                self.status_var.set(
                    f"Preview ready ({job.result.get('width')}x{job.result.get('height')}, "
                    f"{job.result.get('frames')} frame(s))."
                )
                if self._preview_pending:
                    self._preview_pending = False
                    self.root.after(50, self.preview)
            elif job.status == "failed":
                self.status_var.set(f"Preview failed: {job.error}")
                messagebox.showerror("Preview", job.error)
                if self._preview_pending:
                    self._preview_pending = False
                    self.root.after(50, self.preview)
            elif job.status == "cancelled":
                self.status_var.set("Preview cancelled.")
        elif kind == "develop":
            if job.status == "done":
                out = meta.get("output", "")
                self.last_output = out
                self.output_var.set(f"Last export: {Path(out).name}")
                self._show_preview_file(meta.get("preview_out", ""))
                r = job.result or {}
                self.status_var.set(
                    f"Exported {out} ({r.get('width')}x{r.get('height')}, "
                    f"{r.get('frames')} frame(s), {str(r.get('format', '')).upper()})."
                )
                self.stage_var.set("exported")
            elif job.status == "failed":
                self.status_var.set(f"Develop failed: {job.error}")
                messagebox.showerror("Develop & Export", job.error)
            elif job.status == "cancelled":
                self.status_var.set("Develop cancelled â€” no output was written.")
                self.stage_var.set("cancelled")

        self._set_busy(self.manager.busy())
        if not self.manager.busy():
            self.stage_var.set("idle")
            self._update_info()

    def _set_busy(self, busy: bool) -> None:
        state = tk.DISABLED if busy else tk.NORMAL
        for b in self._buttons:
            try:
                b.configure(state=state)
            except tk.TclError:
                pass
        self.cancel_button.configure(state=tk.NORMAL if busy else tk.DISABLED)

    # -------------------------------------------------------------- utils
    def _refresh_tree(self, select_fp: str | None = None) -> None:
        existing = set(self.tree.get_children(""))
        wanted: set[str] = set()
        for e in self.project.exposures:
            iid = str(e.path)
            wanted.add(iid)
            tags: tuple[str, ...] = ()
            if e.rejected:
                tags = ("rejected",)
            elif e.status == "error":
                tags = ("error",)
            state = "rejected" if e.rejected else e.status
            values = (
                e.filename,
                e.captured_display,
                format_shutter(e.exif.get("exposure_seconds")),
                str(e.exif.get("iso") or "-"),
                state,
            )
            image = self._thumbs.get(e.fingerprint, "")
            if iid in existing:
                if image:
                    self.tree.item(iid, values=values, tags=tags, image=image)
                else:
                    self.tree.item(iid, values=values, tags=tags, image="")
            else:
                if image:
                    self.tree.insert("", "end", iid=iid, text="", values=values,
                                     tags=tags, image=image)
                else:
                    self.tree.insert("", "end", iid=iid, text="", values=values, tags=tags)
        for iid in existing - wanted:
            self.tree.delete(iid)
        if select_fp:
            target = None
            for e in self.project.exposures:
                if e.fingerprint == select_fp:
                    target = str(e.path)
                    break
            if target and target in self.tree.get_children(""):
                self.tree.selection_set(target)
                self.tree.see(target)

    def close(self) -> None:
        try:
            self._save_settings()
        except Exception:
            pass
        self.manager.shutdown(timeout=5.0)
        self.root.destroy()

