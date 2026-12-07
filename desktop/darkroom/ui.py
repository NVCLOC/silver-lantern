"""Tkinter desktop UI for the Silver Lantern Digital Darkroom.

The UI is a thin client: thumbnails, previews and final output all come from
the native engine bridge. Drag-and-drop is provided by a vendored TkDND build
on Windows and Linux; when that backend cannot load, the file pickers remain
available and the status bar says drag-and-drop is unavailable.
"""

from __future__ import annotations

import hashlib
import queue
import uuid
from pathlib import Path
from typing import Any

import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from . import calibration as calibration_mod
from . import engine as engine_mod
from . import paths
from . import preview as preview_mod
from . import processing
from . import theme
from .batch import BatchRunner, BatchStore
from .exif import format_aperture, format_focal, format_shutter
from .engine import EngineError
from .errors import explain
from .importers import (
    ImporterRegistry, IncompleteContainerError, default_registry, expand_input_paths,
)
from .jobs import Job, JobManager
from .library import LibraryError, LutAsset, LutLibrary, Recipe, RecipeStore
from .model import (
    BLEND_MODES, DESKTOP_MAX_EXPOSURES, FILM_ENGINES, FORMATS, FUSIONS, HDR_TONEMAPS,
    HIGH_PRECISION_FORMATS, LOOKS, MODE_SEQUENCE, MODE_SINGLE, OUTPUT_DEVELOP, OUTPUT_SLN,
    SLN_MAX_EXPOSURES, SOURCE_CR2, SOURCE_SLN, SR_SCALES, Exposure, FilmSettings, Project,
    desktop_outputs, new_project,
)
from .profiles import ProfileCatalog
from .ui_batch import BatchPanel
from .ui_library import LibraryPanel

BG = theme.BG
PANEL = theme.PANEL
PANEL_2 = theme.PANEL_2
FG = theme.FG
MUTED = theme.MUTED
ACCENT = theme.ACCENT
DANGER = theme.DANGER
OK = theme.OK

FORMAT_LABELS = {
    "jpeg": "JPEG",
    "tiff": "TIFF (8-bit)",
    "tiff16": "TIFF (16-bit, experimental)",
    "dng": "Linear DNG (16-bit, experimental)",
}
FORMAT_BY_LABEL = {label: value for value, label in FORMAT_LABELS.items()}


def _exif_datetime(text: str) -> str:
    """Model ISO-ish capture time -> EXIF ``YYYY:MM:DD HH:MM:SS``."""
    text = str(text or "").strip()
    if len(text) >= 19:
        return text[:10].replace("-", ":") + " " + text[11:19]
    return ""


FILM_SLIDERS = (
    ("push_pull", "Push / pull", -3.0, 3.0, 0.1),
    ("grain_intensity", "Film grain", 0.0, 1.5, 0.01),
    ("halation_intensity", "Halation", 0.0, 1.5, 0.01),
    ("saturation", "Saturation", 0.25, 1.75, 0.01),
    ("contrast", "Contrast", 0.4, 1.6, 0.01),
    ("bloom", "Highlight bloom", 0.0, 0.6, 0.01),
)

ADVANCED_SLIDERS = (
    ("toe", "Toe", 0.0, 1.0, 0.01),
    ("shoulder", "Shoulder", 0.0, 1.0, 0.01),
    ("pivot", "Tonal pivot", 0.02, 0.50, 0.01),
    ("hue_shift", "Hue shift", -1.0, 1.0, 0.01),
    ("grain_shadow_boost", "Grain shadow boost", 0.0, 1.0, 0.01),
    ("grain_highlight_falloff", "Grain highlight falloff", 0.0, 1.0, 0.01),
    ("halation_threshold", "Halation threshold", 0.0, 0.999, 0.01),
    ("halation_red_shift", "Halation red shift", 0.0, 1.0, 0.01),
    ("bloom_radius", "Bloom radius", 0.0, 32.0, 0.1),
    ("bloom_threshold", "Bloom threshold", 0.0, 0.999, 0.01),
    ("bloom_veil", "Bloom veil", 0.0, 1.0, 0.01),
    ("bloom_veil_radius", "Bloom veil radius", 0.0, 32.0, 0.1),
    ("bloom_veil_threshold", "Bloom veil threshold", 0.0, 0.999, 0.01),
    ("shadow_strength", "Shadow tint strength", 0.0, 1.0, 0.01),
    ("highlight_strength", "Highlight tint strength", 0.0, 1.0, 0.01),
    ("shadow_tint_r", "Shadow tint R", 0.5, 1.5, 0.005),
    ("shadow_tint_g", "Shadow tint G", 0.5, 1.5, 0.005),
    ("shadow_tint_b", "Shadow tint B", 0.5, 1.5, 0.005),
    ("highlight_tint_r", "Highlight tint R", 0.5, 1.5, 0.005),
    ("highlight_tint_g", "Highlight tint G", 0.5, 1.5, 0.005),
    ("highlight_tint_b", "Highlight tint B", 0.5, 1.5, 0.005),
)


class DarkroomApp:
    def __init__(self, root: tk.Tk, bridge: engine_mod.Bridge, dnd: tuple | None = None):
        self.root = root
        self.bridge = bridge
        self.dnd = dnd
        self.catalog = ProfileCatalog(bridge)
        self.registry: ImporterRegistry = default_registry(bridge)
        self.lut_library = LutLibrary()
        self.recipe_store = RecipeStore(self.catalog, self.lut_library)
        self.project: Project = Project.load()
        if not self.project.settings.profile:
            self.project.settings = FilmSettings.from_profile(self.catalog.first())
        self.project.settings = self.project.settings.validate()

        self._events: queue.Queue = queue.Queue()
        self.manager = JobManager(bridge, on_event=self._job_event)
        self.batch_store = BatchStore()
        self.batch_runner = BatchRunner(bridge, self.manager, self.batch_store,
                                        on_change=self._batch_changed)
        self.batch_panel: BatchPanel | None = None
        self.library_panel: LibraryPanel | None = None
        self._library_window: tk.Toplevel | None = None
        self._job_meta: dict[str, dict[str, Any]] = {}
        self._queued_cache: set[str] = set()
        self._thumbs: dict[str, tk.PhotoImage] = {}
        self._preview_photo: tk.PhotoImage | None = None
        self._preview_before_photo: tk.PhotoImage | None = None
        self._preview_after_photo: tk.PhotoImage | None = None
        self._preview_item: int | None = None
        self._preview_before_item: int | None = None
        self._preview_before_crop: tk.PhotoImage | None = None
        self._preview_divider: int | None = None
        self._preview_before_label: int | None = None
        self._preview_after_label: int | None = None
        self._preview_file: str = ""
        self._preview_split = 0.5
        self._preview_dragging = False
        self._preview_inflight = False
        self._preview_job_id: str | None = None
        self._preview_current_key = ""
        self._pending_inspect: bool | None = None
        self._preview_has_before = False
        self._preview_compare = tk.BooleanVar(value=True)
        self._preview_bounds_used = (0, 0)
        self._preview_is_inspect = False
        self._preview_resizable = False
        self._resize_after: str | None = None
        self._preview_after: str | None = None
        self._save_after: str | None = None
        self._loading_settings = False
        self._buttons: list[ttk.Button] = []
        self.last_output = ""
        self._closing = False
        self._drain_after: str | None = None
        self._cache_after: str | None = None
        self._sashes_after: str | None = None
        self._notice_after: str | None = None

        try:
            paths.prune_jobs()
        except OSError:
            pass
        self._build_style()
        self._build_ui()
        self._bind_dnd()
        self._load_settings_controls()
        self._refresh_tree(self.project.selected)
        self._update_summary()
        self._update_info()
        self._set_busy(False)
        self._drain_after = self.root.after(100, self._drain_events)
        self._cache_after = self.root.after(250, self._ensure_caches)
        self.root.protocol("WM_DELETE_WINDOW", self.close)

    # ------------------------------------------------------------------ UI
    def _build_style(self) -> None:
        theme.configure_styles(self.root)

    def _build_ui(self) -> None:
        self.root.title("Silver Lantern — Digital Darkroom")
        self.root.geometry("1320x850")
        self.root.minsize(1040, 700)
        self.root.configure(background=BG)
        self.status_var = tk.StringVar(value="Drop CR2 files or folders to begin.")
        self.stage_var = tk.StringVar(value="idle")
        try:
            icon_path = paths.repo_root() / "assets" / "branding" / "sl-icon-v3-shutter-lantern-32.png"
            if icon_path.is_file():
                self._window_icon = tk.PhotoImage(file=str(icon_path))
                self.root.iconphoto(True, self._window_icon)
        except tk.TclError:
            pass

        header = ttk.Frame(self.root, padding=(14, 10, 14, 6))
        header.pack(fill=tk.X)
        mark = tk.Canvas(header, width=26, height=26, background=BG,
                         highlightthickness=0)
        theme.draw_aperture(mark, 13, 13, 10)
        mark.pack(side=tk.LEFT, padx=(0, 7))
        ttk.Label(header, text="SILVER LANTERN", style="Title.TLabel").pack(side=tk.LEFT)
        ttk.Label(header, text="  /  DIGITAL DARKROOM", style="Accent.TLabel").pack(side=tk.LEFT)
        ttk.Label(header, text="Host-side film development · non-destructive · engine-backed",
                  style="Subtitle.TLabel").pack(side=tk.LEFT, padx=(18, 0))
        for text, command in (
            ("Add files", self.choose_files),
            ("Add folder", self.choose_folder),
            ("New sequence", self.new_sequence),
        ):
            b = ttk.Button(header, text=text, command=command)
            b.pack(side=tk.RIGHT, padx=(6, 0))
            self._buttons.append(b)
        library_button = ttk.Button(header, text="Library…", command=self.show_library)
        library_button.pack(side=tk.RIGHT, padx=(6, 0))

        paned = ttk.Panedwindow(self.root, orient=tk.HORIZONTAL)
        self.paned = paned

        footer = ttk.Frame(self.root, padding=(14, 4, 14, 8))
        footer.pack(side=tk.BOTTOM, fill=tk.X)
        ttk.Label(footer, textvariable=self.status_var, style="Muted.TLabel").pack(side=tk.LEFT, fill=tk.X, expand=True)
        ttk.Label(footer, textvariable=self.stage_var, style="Muted.TLabel").pack(side=tk.RIGHT)

        self.batch_panel = BatchPanel(self.root, self)
        self.batch_panel.pack(side=tk.BOTTOM, fill=tk.X, padx=10, pady=(0, 2))

        paned.pack(fill=tk.BOTH, expand=True, padx=10, pady=(4, 6))

        left = ttk.Frame(paned, padding=(0, 0, 8, 0))
        center = ttk.Frame(paned, padding=0)
        right = ttk.Frame(paned, padding=(8, 0, 0, 0))
        paned.add(left, weight=1)
        paned.add(center, weight=3)
        paned.add(right, weight=1)

        self._build_left(left)
        self._build_center(center)
        self._build_right(right)

        self._sashes_after = self.root.after(80, self._place_sashes)
        self._notice_after = self.root.after(120, self._restored_queue_notice)

    def _restored_queue_notice(self) -> None:
        try:
            interrupted = [j for j in self.batch_store.jobs if j.status == "interrupted"]
            if interrupted:
                self.status_var.set(
                    f"Restored {len(interrupted)} interrupted development job(s). "
                    "Press Resume queue to continue from the saved bands.")
            elif self.batch_store.warnings:
                self.status_var.set(self.batch_store.warnings[0])
            elif self.batch_store.jobs:
                self.status_var.set(
                    f"Development queue restored: {len(self.batch_store.jobs)} job(s).")
        except Exception:
            pass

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
        ttk.Button(buttons, text="Inspect", command=self.inspect).pack(side=tk.LEFT, padx=(6, 0))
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
        self.canvas.bind("<Configure>", self._on_canvas_configure)
        self.canvas.bind("<Button-1>", self._on_split_press)
        self.canvas.bind("<B1-Motion>", self._on_split_drag)
        self.canvas.bind("<ButtonRelease-1>", self._on_split_release)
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
        self.inspect_button = ttk.Button(actions, text="Inspect frame", command=self.inspect)
        self.inspect_button.pack(side=tk.LEFT, padx=(6, 0))
        self.export_button = ttk.Button(actions, text="Develop & Export…", style="Accent.TButton",
                                        command=self.export)
        self.export_button.pack(side=tk.LEFT, padx=(8, 0))
        self.cancel_button = ttk.Button(actions, text="Cancel job", style="Danger.TButton",
                                        command=self.cancel_job, state=tk.DISABLED)
        self.cancel_button.pack(side=tk.LEFT, padx=(8, 0))
        self.compare_check = ttk.Checkbutton(
            actions, text="Before / after", variable=self._preview_compare,
            command=self._render_preview_canvas)
        self.compare_check.pack(side=tk.LEFT, padx=(12, 0))
        self._buttons.extend([self.preview_button, self.inspect_button, self.export_button])
        self.output_var = tk.StringVar(value="")
        ttk.Label(actions, textvariable=self.output_var, style="Muted.TLabel").pack(side=tk.RIGHT)

    def _build_right(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.rowconfigure(0, weight=1)
        nb = ttk.Notebook(parent)
        nb.grid(row=0, column=0, sticky="nsew")
        self.right_notebook = nb

        film = ttk.Frame(nb, padding=10)
        seq = ttk.Frame(nb, padding=10)
        adv = ttk.Frame(nb, padding=10)
        mods = ttk.Frame(nb, padding=10)
        nb.add(film, text="Film")
        nb.add(seq, text="Sequence")
        nb.add(adv, text="Advanced")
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

        # Custom LUT (display sRGB, before the film stage) and sensor calibration.
        self.lut_var = tk.StringVar()
        self.calibration_var = tk.StringVar()
        for r, (title, var, choose, clear) in enumerate((
                ("Custom LUT (.cube / .sl3d), graded before the film recipe",
                 self.lut_var, self._choose_lut, self._clear_lut),
                ("Sensor calibration profile (profile.json)",
                 self.calibration_var, self._choose_calibration, self._clear_calibration))):
            base = row + 2 + 3 * r
            ttk.Label(film, text=title, style="Muted.TLabel", wraplength=300,
                      justify=tk.LEFT).grid(row=base, column=0, sticky="w", pady=(12, 0))
            ttk.Label(film, textvariable=var).grid(row=base + 1, column=0, sticky="w")
            line = ttk.Frame(film)
            line.grid(row=base + 2, column=0, sticky="w")
            for col, (text, cmd) in enumerate((("Choose…", choose), ("Clear", clear))):
                b = ttk.Button(line, text=text, command=cmd)
                b.grid(row=0, column=col, padx=(0, 6))
                self._buttons.append(b)
        self._sync_look_labels()

        self._build_advanced_tab(adv)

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
        self.format_var = tk.StringVar(
            value=FORMAT_LABELS.get(self.project.settings.format, "JPEG"))
        self.format_box = ttk.Combobox(seq, textvariable=self.format_var,
                                       values=tuple(FORMAT_LABELS.values()),
                                       state="readonly")
        self.format_box.grid(row=8, column=0, sticky="ew")
        self.format_box.bind("<<ComboboxSelected>>", lambda _e: self._on_format())

        ttk.Label(seq, text="JPEG quality", style="Muted.TLabel").grid(row=9, column=0, sticky="w", pady=(8, 0))
        self.quality_var = tk.IntVar(value=self.project.settings.quality)
        self.quality_spin = ttk.Spinbox(seq, from_=1, to=100, textvariable=self.quality_var,
                                        command=self._on_quality)
        self.quality_spin.grid(row=10, column=0, sticky="w")
        self.quality_spin.bind("<FocusOut>", lambda _e: self._on_quality())
        ttk.Label(seq, text="Output", style="Muted.TLabel").grid(row=11, column=0, sticky="w", pady=(12, 0))
        self.output_choice_var = tk.StringVar(value=self.project.settings.output)
        self.camera_radio = ttk.Radiobutton(
            seq, text=f"Develop on the desktop (1-{DESKTOP_MAX_EXPOSURES} CR2 exposures)",
            variable=self.output_choice_var, value=OUTPUT_DEVELOP, command=self._on_output)
        self.camera_radio.grid(row=12, column=0, sticky="w")
        self.sln_radio = ttk.Radiobutton(
            seq, text=f"Export SLN container (2-{SLN_MAX_EXPOSURES}, optional)",
            variable=self.output_choice_var, value=OUTPUT_SLN, command=self._on_output)
        self.sln_radio.grid(row=13, column=0, sticky="w")

        ttk.Label(seq, text="Fusion", style="Muted.TLabel").grid(row=14, column=0, sticky="w", pady=(10, 0))
        self.fusion_var = tk.StringVar(value=self.project.settings.fusion)
        self.fusion_box = ttk.Combobox(seq, textvariable=self.fusion_var, values=list(FUSIONS),
                                       state="readonly")
        self.fusion_box.grid(row=15, column=0, sticky="ew")
        self.fusion_box.bind("<<ComboboxSelected>>", lambda _e: self._on_fusion())
        ttk.Label(seq, text="Super-resolution scale", style="Muted.TLabel").grid(row=16, column=0, sticky="w", pady=(8, 0))
        self.sr_scale_var = tk.StringVar(value=self.project.settings.sr_scale)
        self.sr_scale_box = ttk.Combobox(seq, textvariable=self.sr_scale_var, values=list(SR_SCALES),
                                         state="readonly")
        self.sr_scale_box.grid(row=17, column=0, sticky="ew")
        self.sr_scale_box.bind("<<ComboboxSelected>>", lambda _e: self._on_sr_scale())
        self.policy_var = tk.StringVar(value="")
        ttk.Label(seq, textvariable=self.policy_var, style="Muted.TLabel", wraplength=300,
                  justify=tk.LEFT).grid(row=18, column=0, sticky="w", pady=(10, 0))
        ttk.Label(
            seq,
            text="blend: the engine's linear-light exposure compositor (no registration). "
                 "denoise: sub-pixel registration + robust multi-frame merge. "
                 "superres: registration + super-resolution (desktop only). "
                 "The preview follows the selected fusion on reduced-resolution proxies; "
                 "cached transforms and local-motion masks keep it aligned without touching originals.",
            style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
        ).grid(row=19, column=0, sticky="w", pady=(8, 0))

        # Modules tab
        mods.columnconfigure(0, weight=1)
        ttk.Label(mods, text="Processing modules", style="Accent.TLabel").grid(row=0, column=0, sticky="w")
        ttk.Label(
            mods,
            text="Stages run in the native engine bridge. A stage that cannot run for the current "
                 "session is refused before the job starts; nothing is simulated.",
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
            tk.Label(mods, text=state if item["available"] else f"UNAVAILABLE — {item['reason']}",
                     background=BG, foreground=color, anchor="w",
                     justify=tk.LEFT, wraplength=300,
                     font=("Segoe UI", 8, "bold")).grid(row=r, column=0, sticky="ew", pady=(0, 6))
            r += 1

    def _add_slider(self, parent, row: int, key: str, label: str,
                    lo: float, hi: float) -> int:
        ttk.Label(parent, text=label, style="Muted.TLabel").grid(
            row=row, column=0, sticky="w", pady=(6, 0))
        row += 1
        line = ttk.Frame(parent)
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
        return row + 1

    def _build_advanced_tab(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.rowconfigure(0, weight=1)
        canvas = tk.Canvas(parent, bg=BG, highlightthickness=0)
        scroll = ttk.Scrollbar(parent, orient="vertical", command=canvas.yview)
        inner = ttk.Frame(canvas)
        window = canvas.create_window((0, 0), window=inner, anchor="nw")
        inner.bind("<Configure>",
                   lambda _e: canvas.configure(scrollregion=canvas.bbox("all")))
        canvas.bind("<Configure>",
                    lambda e: canvas.itemconfigure(window, width=e.width))
        canvas.configure(yscrollcommand=scroll.set)
        canvas.grid(row=0, column=0, sticky="nsew")
        scroll.grid(row=0, column=1, sticky="ns")
        inner.columnconfigure(0, weight=1)

        row = 0
        ttk.Label(inner, text="Film engine", style="Accent.TLabel").grid(
            row=row, column=0, sticky="w")
        row += 1
        self.film_engine_var = tk.StringVar(value=self.project.settings.film_engine)
        self.film_engine_box = ttk.Combobox(
            inner, textvariable=self.film_engine_var, values=list(FILM_ENGINES),
            state="readonly")
        self.film_engine_box.grid(row=row, column=0, sticky="ew", pady=(4, 0))
        self.film_engine_box.bind("<<ComboboxSelected>>", lambda _e: self._on_film_engine())
        row += 1
        ttk.Label(inner, text="Look preset (advanced engine)", style="Muted.TLabel").grid(
            row=row, column=0, sticky="w", pady=(8, 0))
        row += 1
        self.look_var = tk.StringVar(value=self.project.settings.look)
        self.look_box = ttk.Combobox(
            inner, textvariable=self.look_var, values=list(LOOKS), state="readonly")
        self.look_box.grid(row=row, column=0, sticky="ew")
        self.look_box.bind("<<ComboboxSelected>>", lambda _e: self._on_look())
        row += 1
        ttk.Label(
            inner,
            text="The advanced engine applies the tonal response, exposure-dependent grain, "
                 "halation, two-scale bloom and shadow/highlight tints in 8-bit preview and "
                 "in the 16-bit TIFF path. A linear DNG bypasses film and LUT.",
            style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
        ).grid(row=row, column=0, sticky="w", pady=(6, 0))
        row += 1

        ttk.Label(inner, text="HDR reconstruction", style="Accent.TLabel").grid(
            row=row, column=0, sticky="w", pady=(12, 0))
        row += 1
        ttk.Label(inner, text="Tone mapping", style="Muted.TLabel").grid(
            row=row, column=0, sticky="w", pady=(6, 0))
        row += 1
        self.hdr_tonemap_var = tk.StringVar(value=self.project.settings.hdr_tonemap)
        self.hdr_tonemap_box = ttk.Combobox(
            inner, textvariable=self.hdr_tonemap_var, values=list(HDR_TONEMAPS),
            state="readonly")
        self.hdr_tonemap_box.grid(row=row, column=0, sticky="ew")
        self.hdr_tonemap_box.bind("<<ComboboxSelected>>", lambda _e: self._on_hdr_tonemap())
        row += 1
        ttk.Label(inner, text="Tone-map exposure (EV)", style="Muted.TLabel").grid(
            row=row, column=0, sticky="w", pady=(6, 0))
        row += 1
        line = ttk.Frame(inner)
        line.grid(row=row, column=0, sticky="ew")
        line.columnconfigure(0, weight=1)
        self.hdr_exposure_var = tk.DoubleVar(value=self.project.settings.hdr_exposure)
        self.hdr_exposure_value = tk.StringVar(value=f"{self.project.settings.hdr_exposure:.2f}")
        self.hdr_exposure_scale = ttk.Scale(
            line, from_=-6.0, to=6.0, orient=tk.HORIZONTAL, variable=self.hdr_exposure_var,
            command=lambda v: self._on_hdr_exposure(v))
        self.hdr_exposure_scale.grid(row=0, column=0, sticky="ew")
        ttk.Label(line, textvariable=self.hdr_exposure_value, style="Muted.TLabel", width=7,
                  anchor=tk.E).grid(row=0, column=1, padx=(6, 0))
        row += 1
        ttk.Label(inner, text="Tone-map white point", style="Muted.TLabel").grid(
            row=row, column=0, sticky="w", pady=(6, 0))
        row += 1
        line = ttk.Frame(inner)
        line.grid(row=row, column=0, sticky="ew")
        line.columnconfigure(0, weight=1)
        self.hdr_white_var = tk.DoubleVar(value=self.project.settings.hdr_white)
        self.hdr_white_value = tk.StringVar(value=f"{self.project.settings.hdr_white:.2f}")
        self.hdr_white_scale = ttk.Scale(
            line, from_=0.25, to=16.0, orient=tk.HORIZONTAL, variable=self.hdr_white_var,
            command=lambda v: self._on_hdr_white(v))
        self.hdr_white_scale.grid(row=0, column=0, sticky="ew")
        ttk.Label(line, textvariable=self.hdr_white_value, style="Muted.TLabel", width=7,
                  anchor=tk.E).grid(row=0, column=1, padx=(6, 0))
        row += 1
        self.hdr_deghost_var = tk.BooleanVar(value=self.project.settings.hdr_deghost)
        self.hdr_deghost_check = ttk.Checkbutton(
            inner, text="Deghost moving content", variable=self.hdr_deghost_var,
            command=self._on_hdr_deghost)
        self.hdr_deghost_check.grid(row=row, column=0, sticky="w", pady=(8, 0))
        row += 1
        ttk.Label(inner, text="Exposure override (linear, comma-separated; blank = EXIF)",
                  style="Muted.TLabel", wraplength=300, justify=tk.LEFT).grid(
            row=row, column=0, sticky="w", pady=(8, 0))
        row += 1
        self.exposures_var = tk.StringVar(value=self.project.settings.exposures)
        self.exposures_entry = ttk.Entry(inner, textvariable=self.exposures_var)
        self.exposures_entry.grid(row=row, column=0, sticky="ew")
        self.exposures_entry.bind("<FocusOut>", lambda _e: self._on_exposures())
        self.exposures_entry.bind("<Return>", lambda _e: self._on_exposures())
        row += 1

        ttk.Label(inner, text="Advanced film response", style="Accent.TLabel").grid(
            row=row, column=0, sticky="w", pady=(14, 0))
        row += 1
        for key, label, lo, hi, _step in ADVANCED_SLIDERS:
            row = self._add_slider(inner, row, key, label, lo, hi)
        reset = ttk.Button(inner, text="Reset film controls to profile",
                           command=self._apply_profile)
        reset.grid(row=row, column=0, sticky="w", pady=(10, 0))
        self._buttons.append(reset)
        ttk.Label(
            inner,
            text="Values marked from the profile are stored non-destructively in the session "
                 "sidecar; the original CR2 files are never modified.",
            style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
        ).grid(row=row + 1, column=0, sticky="w", pady=(8, 0))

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
            title="Add CR2 exposures or an SLN container",
            filetypes=(("Canon RAW or SLN container", "*.CR2 *.cr2 *.SLN *.sln"),
                       ("Canon RAW", "*.CR2 *.cr2"), ("SLN container", "*.SLN *.sln"),
                       ("All files", "*.*")),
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
        self._reset_project()
        self._show_placeholder("New sequence. Drop CR2 exposures or an SLN container to begin.")
        self.status_var.set("New sequence ready.")

    def _reset_project(self, settings: FilmSettings | None = None) -> None:
        self.project = new_project(self.catalog.first())
        if settings is not None:
            self.project.settings = settings
        self.project.sidecar = paths.sessions_dir() / "session.json"
        self.project.save()
        self._thumbs.clear()
        self._queued_cache.clear()
        self._refresh_tree()
        self._load_settings_controls()
        self._update_summary()
        self._update_info()

    def import_paths(self, items: list[Path]) -> None:
        candidates = expand_input_paths(items, [".cr2", ".sln"])
        if not candidates:
            self.status_var.set("No CR2 files or SLN containers found in the dropped selection.")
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
                found = list(importer.iter_exposures(path))
            except IncompleteContainerError as exc:
                self._offer_recovery(exc)
                continue
            except Exception as exc:  # importer reports a user-facing reason
                errors.append(f"{path.name}: {exc}")
                continue
            for imported in found:
                try:
                    self.project.add(imported)
                except ValueError as exc:  # mixed sources or a second container
                    errors.append(f"{path.name}: {exc}")
                    break
                added += 1
        self.project.sort()
        if not self.project.selected and self.project.exposures:
            self.project.selected = self.project.exposures[0].fingerprint
        if added and self.project.name == "Untitled sequence":
            first = Path(candidates[0])
            self.project.name = (first.stem if self.project.source_kind == SOURCE_SLN
                                 else first.parent.name) or "Sequence"
        self.project.save()
        self._refresh_tree(self.project.selected)
        self._update_summary()
        if self.project.selected:
            self._on_select()
        self._ensure_caches()
        if getattr(self, "batch_panel", None) is not None:
            self.batch_panel._update_preview()
        if errors:
            self.status_var.set(f"Added {added} exposure(s); {len(errors)} skipped. " + errors[0])
        else:
            self.status_var.set(f"Added {added} exposure(s). Preparing preview caches…")

    def _offer_recovery(self, exc: IncompleteContainerError) -> None:
        if exc.recoverable < 2 or not messagebox.askyesno(
            "Incomplete SLN container",
            f"{exc}.\n\nRecover the intact exposures into a new container? "
            "The damaged file is kept unchanged.",
        ):
            if exc.recoverable < 2:
                messagebox.showerror("Incomplete SLN container", f"{exc}. Nothing can be recovered.")
            return
        target = filedialog.asksaveasfilename(
            title="Save the recovered container", defaultextension=".sln",
            initialdir=str(exc.path.parent), initialfile=f"{exc.path.stem}-recovered.sln",
            filetypes=(("SLN container", "*.sln"),),
        )
        if not target:
            return
        out = Path(target)
        job = self.manager.submit("sln-recover", f"Recovering {exc.path.name}",
                                  self.bridge.sln_recover_args(exc.path, out),
                                  cleanup=[Path(str(out) + ".part")])
        self._job_meta[job.id] = {"kind": "sln-recover", "output": str(out)}
        self._set_busy(True)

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
        for e in self.project.exposures:
            if e.key == iid:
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
            for key, *_ in ADVANCED_SLIDERS:
                value = getattr(s, key)
                if value is None:
                    value = float(profile.values.get(key, 0.0))
                self._scale_vars[key].set(float(value))
                self._scale_value_vars[key].set(f"{float(value):.2f}")
            self.film_engine_var.set(s.film_engine)
            self.look_var.set(s.look)
            self.hdr_tonemap_var.set(s.hdr_tonemap)
            self.hdr_exposure_var.set(s.hdr_exposure)
            self.hdr_exposure_value.set(f"{s.hdr_exposure:.2f}")
            self.hdr_white_var.set(s.hdr_white)
            self.hdr_white_value.set(f"{s.hdr_white:.2f}")
            self.hdr_deghost_var.set(bool(s.hdr_deghost))
            self.exposures_var.set(s.exposures)
            self.mode_var.set(s.mode)
            self.blend_var.set(s.blend)
            self.weight_var.set(s.weight)
            self.format_var.set(FORMAT_LABELS.get(s.format, "JPEG"))
            self.quality_var.set(int(s.quality))
            self.output_choice_var.set(s.output)
            self.fusion_var.set(s.fusion)
            self.sr_scale_var.set(s.sr_scale)
            self._sync_look_labels()
            self._sync_hdr_state()
            self._sync_mode_state()
        finally:
            self._loading_settings = False
        if getattr(self, "batch_panel", None) is not None:
            self.batch_panel._update_preview()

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
        new.output, new.fusion, new.sr_scale = old.output, old.fusion, old.sr_scale
        new.ram_budget_mb = old.ram_budget_mb
        new.film_engine, new.look = old.film_engine, old.look
        new.hdr_tonemap, new.hdr_exposure, new.hdr_white = (
            old.hdr_tonemap, old.hdr_exposure, old.hdr_white)
        new.hdr_deghost, new.exposures = old.hdr_deghost, old.exposures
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

    def _sync_look_labels(self) -> None:
        s = self.project.settings
        self.lut_var.set(Path(s.lut).name if s.lut else "None")
        self.calibration_var.set(Path(s.calibration).name if s.calibration else
                                 "None (engine black level, no defect repair)")

    def _choose_lut(self) -> None:
        path = filedialog.askopenfilename(
            title="Import a 3D LUT into the library",
            filetypes=[("3D LUT", "*.cube *.sl3d"), ("All files", "*.*")])
        if not path:
            return
        asset = self.import_lut(Path(path))
        if asset is not None:
            self.use_lut(asset)

    def _clear_lut(self) -> None:
        self.project.settings.lut = ""
        self._sync_look_labels()
        self._save_settings_soon()
        self._request_preview(False)

    def _choose_calibration(self) -> None:
        path = filedialog.askopenfilename(
            title="Choose a sensor calibration profile",
            filetypes=[("Calibration profile", "*.json"), ("All files", "*.*")])
        if not path:
            return
        try:
            calibration_mod.load(path)
        except calibration_mod.CalibrationError as exc:
            messagebox.showerror("Sensor calibration", str(exc))
            return
        self.project.settings.calibration = path
        self._calibration_changed()

    def _clear_calibration(self) -> None:
        self.project.settings.calibration = ""
        self._calibration_changed()

    def _calibration_changed(self) -> None:
        self._cal_profile = None
        self._sync_look_labels()
        self._save_settings_soon()
        for e in self.project.exposures:      # proxies are keyed by calibration
            e.cache_path = ""
        self._ensure_caches()

    def _calibration_args(self, exposures: list[Exposure]) -> list[str]:
        path = self.project.settings.calibration
        if not path:
            return []
        cached = getattr(self, "_cal_profile", None)
        try:
            if not cached or cached[0] != path:
                cached = (path, calibration_mod.load(path))
                self._cal_profile = cached
            return calibration_mod.bridge_args(cached[1], [(e.exif or {}).get("iso") for e in exposures])
        except calibration_mod.CalibrationError as exc:
            self.status_var.set(f"Sensor calibration not applied: {exc}")
            return []

    def calibration_args(self, exposures: list[Exposure]) -> list[str]:
        """Public wrapper used by the batch planner."""
        return self._calibration_args(exposures)

    def profile_path_for(self, settings: FilmSettings) -> Path:
        return paths.profiles_dir() / settings.profile

    def default_batch_output_dir(self) -> Path:
        target = paths.exports_dir()
        try:
            target.mkdir(parents=True, exist_ok=True)
        except OSError:
            pass
        return target

    # ------------------------------------------------------------ library
    def show_library(self) -> tk.Toplevel | None:
        """Open or focus the recipe/LUT library window."""
        if self._library_window is not None:
            try:
                if self._library_window.winfo_exists():
                    self._library_window.deiconify()
                    self._library_window.lift()
                    return self._library_window
            except tk.TclError:
                pass
        win = tk.Toplevel(self.root)
        win.title("Silver Lantern - Recipe & LUT Library")
        win.configure(background=BG)
        win.geometry("440x720+120+80")
        win.minsize(390, 600)
        try:
            if getattr(self, "_window_icon", None) is not None:
                win.iconphoto(True, self._window_icon)
        except tk.TclError:
            pass
        panel = LibraryPanel(win, self)
        panel.pack(fill=tk.BOTH, expand=True)
        self._library_window = win
        self.library_panel = panel
        win.protocol("WM_DELETE_WINDOW", self._close_library)

        def _gone(_event=None):
            # Keep the application-level reference truthful if the window is
            # closed through the window manager or a child destroy.
            if self._library_window is win:
                self._library_window = None
                self.library_panel = None
        win.bind("<Destroy>", _gone, add="+")
        win.after(60, lambda: panel.recipe_tree.focus_set())
        return win

    def _close_library(self) -> None:
        if self._library_window is not None:
            try:
                self._library_window.destroy()
            except tk.TclError:
                pass
        self._library_window = None
        self.library_panel = None

    def _refresh_library(self) -> None:
        panel = self.library_panel
        if panel is None:
            return
        try:
            if panel.winfo_exists():
                panel.refresh()
        except tk.TclError:
            self.library_panel = None

    def apply_recipe(self, recipe: Recipe) -> None:
        try:
            settings, warnings = self.recipe_store.apply(recipe, self.project.settings)
        except (LibraryError, ValueError) as exc:
            messagebox.showerror("Recipe library", str(exc))
            return
        self.project.settings = settings.validate()
        self._load_settings_controls()
        self._sync_look_labels()
        self._save_settings()
        self._schedule_preview()
        self.status_var.set(f"Applied recipe “{recipe.name}”.")
        if warnings:
            self.status_var.set(f"Applied recipe “{recipe.name}” — {warnings[0]}")
        self._refresh_library()

    def settings_for_recipe(self, key: str) -> tuple[FilmSettings, list[str]]:
        if not key:
            return FilmSettings.from_dict(self.project.settings.to_dict()), []
        recipe = self.recipe_store.get(key)
        if recipe is None:
            raise LibraryError("that recipe is no longer in the library; refresh the library")
        return self.recipe_store.apply(recipe, self.project.settings)

    def save_current_recipe(self, name: str, *, description: str = "",
                            tags: list[str] | None = None) -> Recipe | None:
        try:
            recipe = self.recipe_store.save(
                name, self.project.settings, description=description, tags=tags or ())
        except (LibraryError, ValueError) as exc:
            messagebox.showerror("Recipe library", str(exc))
            return None
        self.status_var.set(f"Saved recipe “{recipe.name}” in the recipe library.")
        self._refresh_library()
        return recipe

    def import_recipe_files(self, files: list[Path]) -> int:
        added = 0
        warnings: list[str] = []
        errors: list[str] = []
        for path in files:
            try:
                recipe, notes = self.recipe_store.import_file(path)
            except (LibraryError, ValueError) as exc:
                errors.append(f"{path.name}: {exc}")
                continue
            added += 1
            warnings.extend(notes)
        self._refresh_library()
        if errors:
            self.status_var.set(f"Imported {added} recipe(s); {len(errors)} failed: {errors[0]}")
            messagebox.showerror("Recipe import", "\n".join(errors[:8]))
        elif warnings:
            self.status_var.set(f"Imported {added} recipe(s). {warnings[0]}")
        else:
            self.status_var.set(f"Imported {added} recipe(s) into the library.")
        return added

    def export_recipe(self, recipe: Recipe, path: Path) -> Path | None:
        try:
            out = self.recipe_store.export(recipe, path)
        except LibraryError as exc:
            messagebox.showerror("Recipe export", str(exc))
            return None
        self.status_var.set(f"Exported “{recipe.name}” to {out}.")
        return out

    def delete_recipe(self, recipe: Recipe) -> bool:
        try:
            removed = self.recipe_store.delete(recipe)
        except LibraryError as exc:
            messagebox.showerror("Recipe library", str(exc))
            return False
        if removed:
            self.status_var.set(f"Deleted recipe “{recipe.name}”.")
        return removed

    def import_lut(self, path: Path) -> LutAsset | None:
        try:
            asset = self.lut_library.import_file(path)
        except LibraryError as exc:
            messagebox.showerror("LUT library", str(exc))
            return None
        self.status_var.set(f"Imported LUT “{asset.label}” into the managed library.")
        self._refresh_library()
        return asset

    def use_lut(self, asset: LutAsset) -> None:
        self.project.settings.lut = str(asset.path)
        self._sync_look_labels()
        self._save_settings_soon()
        self._request_preview(False)
        self.status_var.set(f"Using LUT “{asset.label}” before the film recipe.")

    def remove_lut(self, asset: LutAsset) -> bool:
        try:
            removed = self.lut_library.remove(asset)
        except LibraryError as exc:
            messagebox.showerror("LUT library", str(exc))
            return False
        if removed:
            if self.project.settings.lut and Path(self.project.settings.lut) == asset.path:
                self.project.settings.lut = ""
                self._sync_look_labels()
                self._save_settings_soon()
                self._request_preview(False)
            self.status_var.set(f"Removed the managed LUT “{asset.label}”.")
        self._refresh_library()
        return removed

    def _batch_changed(self) -> None:
        panel = getattr(self, "batch_panel", None)
        if panel is not None:
            try:
                panel.refresh()
            except tk.TclError:
                pass

    def _on_output(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.output = self.output_choice_var.get()
        self._sync_mode_state()
        self._save_settings_soon()

    def _on_fusion(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.fusion = self.fusion_var.get()
        self._sync_mode_state()
        self._save_settings_soon()

    def _on_sr_scale(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.sr_scale = self.sr_scale_var.get()
        self._save_settings_soon()

    def _on_film_engine(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.film_engine = self.film_engine_var.get()
        self._save_settings_soon()
        self._schedule_preview()

    def _on_look(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.look = self.look_var.get()
        self._save_settings_soon()
        self._schedule_preview()

    def _on_hdr_tonemap(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.hdr_tonemap = self.hdr_tonemap_var.get()
        self._save_settings_soon()
        self._schedule_preview()

    def _on_hdr_exposure(self, value: str) -> None:
        if self._loading_settings:
            return
        try:
            f = float(value)
        except ValueError:
            return
        self.project.settings.hdr_exposure = f
        self.hdr_exposure_value.set(f"{f:.2f}")
        self._save_settings_soon()
        self._schedule_preview()

    def _on_hdr_white(self, value: str) -> None:
        if self._loading_settings:
            return
        try:
            f = float(value)
        except ValueError:
            return
        self.project.settings.hdr_white = f
        self.hdr_white_value.set(f"{f:.2f}")
        self._save_settings_soon()
        self._schedule_preview()

    def _on_hdr_deghost(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.hdr_deghost = bool(self.hdr_deghost_var.get())
        self._save_settings_soon()
        self._schedule_preview()

    def _on_exposures(self) -> None:
        if self._loading_settings:
            return
        self.project.settings.exposures = self.exposures_var.get().strip()
        self._save_settings_soon()
        self._schedule_preview()

    def _sync_hdr_state(self) -> None:
        enabled = self.project.settings.fusion == "hdr"
        state = tk.NORMAL if enabled else tk.DISABLED
        box_state = "readonly" if enabled else tk.DISABLED
        self.hdr_tonemap_box.configure(state=box_state)
        self.hdr_exposure_scale.configure(state=state)
        self.hdr_white_scale.configure(state=state)
        self.hdr_deghost_check.configure(state=state)
        self.exposures_entry.configure(state=state)

    def _on_format(self) -> None:
        if self._loading_settings:
            return
        value = FORMAT_BY_LABEL.get(self.format_var.get(), "jpeg")
        self.project.settings.format = value if value in FORMATS else "jpeg"
        self.project.settings = self.project.settings.validate()
        self.fusion_var.set(self.project.settings.fusion)
        self._sync_mode_state()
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
        s = self.project.settings
        sequence = s.mode == MODE_SEQUENCE
        self.blend_box.configure(state="readonly" if sequence else tk.DISABLED)
        self.weight_scale.configure(state=tk.NORMAL if (sequence and s.blend == "weighted") else tk.DISABLED)
        kind = self.project.source_kind
        n = len(self.project.active())
        output = self.project.effective_output()
        # Exactly one output: desktop development (1-64) or SLN export (2-64).
        cr2 = kind == SOURCE_CR2
        allowed = desktop_outputs(n) if cr2 else ()
        self.camera_radio.configure(state=tk.NORMAL if OUTPUT_DEVELOP in allowed else tk.DISABLED)
        self.sln_radio.configure(state=tk.NORMAL if OUTPUT_SLN in allowed else tk.DISABLED)
        self.output_choice_var.set(output or "")
        self.export_button.configure(
            text="Export SLN container…" if output == OUTPUT_SLN else "Develop & Export…")
        high_precision = s.format in HIGH_PRECISION_FORMATS
        self.quality_spin.configure(state=tk.NORMAL if s.format == "jpeg" else tk.DISABLED)
        fusions = list(FUSIONS)
        if high_precision:
            # 16-bit supports the linear blend and HDR; denoise/superres stay 8-bit.
            fusions = ["blend", "hdr"]
            if s.fusion not in fusions:
                s.fusion = "blend"
                self.fusion_var.set("blend")
        self.fusion_box.configure(
            values=fusions,
            state="readonly" if (sequence and output != OUTPUT_SLN) else tk.DISABLED)
        self.sr_scale_box.configure(
            state="readonly" if s.fusion == "superres" else tk.DISABLED)
        if kind == SOURCE_SLN:
            note = f"SLN container: {n} exposure(s) developed on the desktop."
            if s.fusion != "blend" and n < 2:
                note += " Registration needs at least two accepted exposures."
        elif kind == SOURCE_CR2 and n > SLN_MAX_EXPOSURES:
            note = f"{n} exposures: reject or split the sequence to the {SLN_MAX_EXPOSURES}-exposure SLN limit."
        elif kind == SOURCE_CR2 and output == OUTPUT_SLN:
            note = f"{n} exposures will be exported to an SLN container for later development."
        elif kind == SOURCE_CR2:
            note = (f"{n} exposure(s): desktop development (up to {DESKTOP_MAX_EXPOSURES}; "
                    "the camera's own limit of 8 does not apply here).")
        else:
            note = ""
        if high_precision:
            note += (" 16-bit export reconstructs linear samples directly from the RAW. "
                     "HDR reconstruction is available; denoise and super-resolution remain 8-bit.")
            if s.format == "dng":
                note += " A linear DNG is scene-linear: LUT and film are bypassed."
        self.policy_var.set(note)
        self._sync_hdr_state()

    def _save_settings_soon(self) -> None:
        if getattr(self, "_closing", False):
            # close() saves synchronously; a timer scheduled now would fire
            # after the root is destroyed ("invalid command name ...").
            return
        if self._save_after:
            try:
                self.root.after_cancel(self._save_after)
            except tk.TclError:
                pass
        self._save_after = self.root.after(500, self._save_settings)

    def _save_settings(self) -> None:
        # A direct call supersedes a pending debounced save; cancel the timer
        # rather than orphan it (an orphan fires after close() destroys root).
        if self._save_after:
            try:
                self.root.after_cancel(self._save_after)
            except tk.TclError:
                pass
        self._save_after = None
        try:
            self.project.settings = self.project.settings.validate()
            self.project.save()
        except OSError as exc:
            self.status_var.set(f"Could not save session: {exc}")

    # ------------------------------------------------------------- caches
    def _cache_paths(self, e: Exposure) -> tuple[Path, Path, Path]:
        return paths.ppm_paths_for(e.path, e.entry,
                                   calibration_mod.identity(self._calibration_args([e])))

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
                    self.bridge.cache_args(e.path, cache, 1200, 900, entry=e.entry,
                                           calibration=self._calibration_args([e])),
                    # an SLN entry is extracted to <cache>.part.cr2 while it develops
                    cleanup=[Path(str(cache) + ".part"), Path(str(cache) + ".part.cr2"),
                             Path(str(cache) + ".part.cr2.part")],
                )
                self._job_meta[job.id] = {"kind": "cache", "fingerprint": e.fingerprint,
                                          "cache": str(cache), "thumb": str(thumb)}
                self._queued_cache.add(e.fingerprint)
                queued += 1
        self._refresh_tree(self.project.selected)
        self._update_summary()
        if queued:
            self._set_busy(True)
            self.status_var.set(f"Preparing {queued} preview cache(s)…")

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
        where = (f"Container: {self.project.container}" if self.project.source_kind == SOURCE_SLN
                 else f"Folder: {self.project.exposures[0].path.parent}")
        self.summary_var.set(
            f"{self.project.name}\n{n} exposure(s) · {accepted} accepted · "
            f"{n - accepted} rejected\n{where}"
        )
        self._sync_mode_state()

    def _update_info(self) -> None:
        e = self.project.selected_exposure()
        if e is None:
            self.info_var.set("")
            return
        x = e.exif
        eng = e.engine
        lines = [
            f"{e.filename}   {'REJECTED' if e.rejected else 'accepted'}   [{e.status}]",
            f"Captured {e.captured_display}   ·   {format_shutter(x.get('exposure_seconds'))}   ·   "
            f"{format_aperture(x.get('fnumber'))}   ·   ISO {x.get('iso') or '-'}   ·   "
            f"{format_focal(x.get('focal_mm'))}",
            f"Camera {x.get('model') or eng.get('model') or '-'}   ·   RAW {eng.get('raw_width', '?')}x"
            f"{eng.get('raw_height', '?')} @ {eng.get('bits', '?')} bit   ·   "
            f"developed {eng.get('output_width', '?')}x{eng.get('output_height', '?')}",
        ]
        if e.entry is not None:
            lines[2] = (f"Camera {x.get('model') or eng.get('model') or '-'}   ·   SLN entry {e.entry + 1} "
                        f"of {e.path.name}   ·   sha256 {e.sha256[:16]}…")
        if e.error:
            lines.append(f"Error: {e.error}")
        self.info_var.set("\n".join(lines))

    def _show_placeholder(self, text: str) -> None:
        self.canvas.delete("all")
        self._preview_item = self.canvas.create_text(
            10, 10, anchor="nw", fill=MUTED, font=("Segoe UI", 11), text=text
        )
        self._preview_photo = None
        self._preview_after_photo = None
        self._preview_before_photo = None
        self._preview_has_before = False
        self._preview_before_item = None
        self._preview_before_crop = None
        self._preview_divider = None
        self._preview_before_label = None
        self._preview_after_label = None
        self._preview_file = ""
        try:
            self.compare_check.configure(state=tk.DISABLED)
        except tk.TclError:
            pass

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

    def _preview_key(self, exposures: list[Exposure], inspect: bool) -> str:
        s = self.project.settings
        max_w, max_h = self._preview_bounds()
        material = [
            "inspect" if inspect else "recipe", s.mode, s.profile, s.blend,
            f"{s.weight:.6f}", s.fusion, s.sr_scale, str(max_w), str(max_h), s.lut,
            s.film_engine, s.look, s.hdr_tonemap, f"{s.hdr_exposure:.6f}",
            f"{s.hdr_white:.6f}", str(bool(s.hdr_deghost)), s.exposures,
        ]
        for key, value in sorted(s.overrides().items()):
            material.append(f"{key}={float(value):.6f}")
        material.extend(f"{e.fingerprint}:{e.cache_path}" for e in exposures)
        return hashlib.sha1("|".join(material).encode("utf-8", "surrogatepass")).hexdigest()

    def preview(self) -> None:
        self._request_preview(False)

    def inspect(self) -> None:
        self._request_preview(True)

    def _request_preview(self, inspect: bool) -> None:
        if inspect:
            selected = self.project.selected_exposure()
            exposures = [selected] if selected is not None else []
            if not exposures:
                self._show_placeholder("Select an exposure to inspect.")
                return
        else:
            exposures = self.project.active()
            if not exposures:
                if (self.project.settings.mode == MODE_SINGLE
                        and self.project.selected_exposure() is not None):
                    self._show_placeholder("Selected exposure is rejected.\n"
                                           "Restore it to develop, or choose another frame.")
                else:
                    self._show_placeholder("No accepted exposures. Add CR2 files or restore a rejected frame.")
                return

        missing = [e for e in exposures if not e.cache_path or not Path(e.cache_path).is_file()]
        if missing:
            self._ensure_caches()
            self._pending_inspect = inspect
            self.status_var.set("Waiting for preview caches…")
            return

        key = self._preview_key(exposures, inspect)
        if self._preview_inflight:
            if key == self._preview_current_key:
                return
            # A newer request supersedes the running one: terminate only that
            # preview job, then start the newest request when it reports back.
            self._pending_inspect = inspect
            if self._preview_job_id:
                self.manager.cancel(self._preview_job_id)
            self.status_var.set("Updating preview…")
            return
        self._submit_preview(exposures, inspect, key)

    def _exposure_csv(self, exposures: list[Exposure], reference: int) -> str:
        """Relative linear exposures for HDR preview proxies.

        The preview bridge receives cached PPMs, not CR2s, so it cannot read
        EXIF itself. Compute E_i = t_i * ISO_i / N_i^2 from the session's EXIF
        and let the bridge normalise against the reference. An explicit user
        override always wins; missing metadata leaves the bridge default.
        """
        s = self.project.settings
        if s.exposures:
            return s.exposures
        values: list[float] = []
        for e in exposures:
            ex = e.exif or {}
            t = ex.get("exposure_seconds")
            iso = ex.get("iso")
            fn = ex.get("fnumber")
            try:
                t = float(t) if t is not None else 0.0
                iso = float(iso) if iso is not None else 0.0
                fn = float(fn) if fn else 1.0
            except (TypeError, ValueError):
                return ""
            if t <= 0.0 or iso <= 0.0 or fn <= 0.0:
                return ""
            values.append(t * iso / (fn * fn))
        if len(values) != len(exposures) or not (0 <= reference < len(values)):
            return ""
        ref = values[reference]
        if ref <= 0.0:
            return ""
        return ",".join(f"{v / ref:.6f}" for v in values)

    def _submit_preview(self, exposures: list[Exposure], inspect: bool, key: str) -> None:
        try:
            profile = self.catalog.get(self.project.settings.profile)
        except Exception as exc:
            messagebox.showerror("Film profile", str(exc))
            return
        s = self.project.settings
        max_w, max_h = self._preview_bounds()
        files = preview_mod.preview_files(
            paths.cache_dir(), self.project.seed(), s.mode,
            inspect=exposures[0].fingerprint if inspect else None,
        )
        reference = 0
        if not inspect:
            selected = self.project.selected_exposure()
            if selected in exposures:
                reference = exposures.index(selected)
            else:
                reference = len(exposures) // 2
        fusion = "blend"
        if not inspect and len(exposures) >= 2:
            fusion = s.fusion
        blend = "single" if (inspect or s.mode == MODE_SINGLE) else s.blend
        reg_cache = None
        if fusion != "blend":
            reg_cache = preview_mod.registration_cache_path(
                paths.cache_dir(), [Path(e.cache_path) for e in exposures], reference)
        dng = s.format == "dng"
        args = self.bridge.preview_args(
            [e.cache_path for e in exposures], files.after,
            None if dng else profile.path, blend,
            s.weight, self.project.seed(), max_w, max_h, s.overrides(),
            fusion=fusion, before_out=files.before,
            mask_out=files.mask if fusion != "blend" else None,
            reg_cache=reg_cache, reference=reference,
            lut=None if dng else (s.lut or None),
            film_engine=s.film_engine, look=("neutral" if dng else s.look),
            hdr_tonemap=s.hdr_tonemap, hdr_exposure=s.hdr_exposure,
            hdr_white=s.hdr_white, hdr_deghost=s.hdr_deghost,
            exposures=self._exposure_csv(exposures, reference) if fusion == "hdr" else "",
        )
        job = self.manager.submit(
            "preview", "Rendering preview", args,
            cleanup=[Path(str(files.after) + ".part"), Path(str(files.before) + ".part"),
                     Path(str(files.mask) + ".part")])
        self._job_meta[job.id] = {
            "kind": "preview", "preview_out": str(files.after),
            "before_out": str(files.before), "mask_out": str(files.mask),
            "inspect": inspect, "fusion": fusion,
        }
        self._preview_inflight = True
        self._preview_job_id = job.id
        self._preview_current_key = key
        self._preview_is_inspect = inspect
        self._preview_bounds_used = (max_w, max_h)
        self._pending_inspect = None
        self._set_busy(True)
        what = ("Inspecting " + exposures[0].filename) if inspect else (
            f"Rendering preview from {len(exposures)} exposure(s)")
        mode = ("HDR reconstruction" if fusion == "hdr" else
                "registered" if fusion != "blend" else "unaligned blend")
        film = "no film (linear DNG)" if dng else profile.name
        self.status_var.set(f"{what} with {film} ({mode}).")

    def _show_preview_file(self, path: str | Path, before: str | Path | None = None,
                           resizable: bool = True) -> None:
        try:
            photo = tk.PhotoImage(file=str(path))
        except tk.TclError as exc:
            self.status_var.set(f"Cannot display preview: {exc}")
            return
        self._preview_resizable = resizable
        before_photo = None
        if before:
            try:
                before_photo = tk.PhotoImage(file=str(before))
            except tk.TclError:
                before_photo = None
        self._preview_photo = photo
        self._preview_after_photo = photo
        self._preview_before_photo = before_photo
        self._preview_has_before = before_photo is not None
        self._preview_compare.set(before_photo is not None)
        self._preview_file = str(path)
        self._render_preview_canvas()

    def _clear_preview_items(self) -> None:
        for item in (self._preview_item, self._preview_before_item, self._preview_divider,
                     self._preview_before_label, self._preview_after_label):
            if item is not None:
                try:
                    self.canvas.delete(item)
                except tk.TclError:
                    pass
        self._preview_item = None
        self._preview_before_item = None
        self._preview_before_crop = None
        self._preview_divider = None
        self._preview_before_label = None
        self._preview_after_label = None

    def _render_preview_canvas(self) -> None:
        if self._preview_after_photo is None:
            return
        self._clear_preview_items()
        w = self._preview_after_photo.width()
        h = self._preview_after_photo.height()
        cw = max(1, self.canvas.winfo_width())
        ch = max(1, self.canvas.winfo_height())
        x = max(0, (cw - w) // 2)
        y = max(0, (ch - h) // 2)
        self._preview_item = self.canvas.create_image(x, y, anchor=tk.NW,
                                                      image=self._preview_after_photo)
        if not (self._preview_has_before and self._preview_compare.get()
                and self._preview_before_photo is not None):
            self.compare_check.configure(state=tk.NORMAL if self._preview_has_before else tk.DISABLED)
            return
        self.compare_check.configure(state=tk.NORMAL)
        split = max(0, min(w, int(round(w * self._preview_split))))
        if split > 0:
            cropped = tk.PhotoImage(width=split, height=h)
            self.root.tk.call(str(cropped), "copy", str(self._preview_before_photo),
                              "-from", 0, 0, split, h, "-to", 0, 0)
            self._preview_before_crop = cropped
            self._preview_before_item = self.canvas.create_image(x, y, anchor=tk.NW,
                                                                 image=cropped)
        self._preview_divider = self.canvas.create_line(
            x + split, y, x + split, y + h, fill=ACCENT, width=2)
        self._preview_before_label = self.canvas.create_text(
            x + 10, y + 10, anchor=tk.NW, text="BEFORE", fill="#ffffff",
            font=("Segoe UI", 9, "bold"))
        self._preview_after_label = self.canvas.create_text(
            x + w - 10, y + 10, anchor=tk.NE, text="AFTER", fill="#ffffff",
            font=("Segoe UI", 9, "bold"))

    def _center_preview(self) -> None:
        self._render_preview_canvas()

    def _on_canvas_configure(self, _event=None) -> None:
        if self._preview_after_photo is not None:
            self._render_preview_canvas()
            max_w, max_h = self._preview_bounds()
            old_w, old_h = self._preview_bounds_used
            if (self._preview_resizable and old_w and old_h
                    and (abs(max_w - old_w) > max(48, old_w // 8)
                         or abs(max_h - old_h) > max(48, old_h // 8))):
                if self._resize_after:
                    try:
                        self.root.after_cancel(self._resize_after)
                    except tk.TclError:
                        pass
                inspect = self._preview_is_inspect
                self._resize_after = self.root.after(
                    420, lambda: self._resize_preview(inspect))

    def _resize_preview(self, inspect: bool) -> None:
        self._resize_after = None
        self._request_preview(inspect)

    def _on_split_press(self, event) -> None:
        if not (self._preview_has_before and self._preview_compare.get()
                and self._preview_photo is not None):
            return
        self._preview_dragging = True
        self._set_split_from_event(event)

    def _on_split_drag(self, event) -> None:
        if self._preview_dragging:
            self._set_split_from_event(event)

    def _on_split_release(self, _event) -> None:
        self._preview_dragging = False

    def _set_split_from_event(self, event) -> None:
        w = self._preview_photo.width() if self._preview_photo is not None else 1
        cw = max(1, self.canvas.winfo_width())
        ch = max(1, self.canvas.winfo_height())
        x0 = max(0, (cw - w) // 2)
        ratio = (event.x - x0) / max(1, w)
        self._preview_split = max(0.02, min(0.98, ratio))
        self._render_preview_canvas()

    # ------------------------------------------------------------- export
    def export(self) -> None:
        active = self.project.active()
        if not active:
            messagebox.showinfo("Develop", "No accepted exposures are selected for development.")
            return
        s = self.project.settings
        output = self.project.effective_output()
        if output == OUTPUT_SLN:
            self.export_sln(active)
            return
        sln = self.project.source_kind == SOURCE_SLN
        if not sln and output is None:
            messagebox.showerror("Develop & Export", self.policy_var.get())
            return
        fusion = s.fusion if s.mode == MODE_SEQUENCE else "blend"
        try:
            processing.plan_for(processing.ProcessingRequest(
                exposures=tuple(e.path for e in active),
                settings={"source": self.project.source_kind, "fusion": fusion}))
        except ValueError as exc:
            messagebox.showerror("Develop & Export", str(exc))
            return
        high_precision = s.format in HIGH_PRECISION_FORMATS
        if high_precision and s.mode == MODE_SEQUENCE and s.fusion in ("denoise", "superres"):
            messagebox.showerror(
                "Develop & Export",
                "The 16-bit export supports the linear blend and HDR reconstruction. "
                "Choose blend or HDR, or select JPEG / 8-bit TIFF for registered "
                "denoise or super-resolution.")
            return
        if high_precision and s.format == "tiff16" and s.film_engine == "legacy":
            messagebox.showerror(
                "Develop & Export",
                "The legacy film renderer is 8-bit. Choose the advanced film engine for "
                "16-bit TIFF, or export JPEG / 8-bit TIFF.")
            return
        ext = {"jpeg": ".jpg", "tiff": ".tif", "tiff16": ".tif", "dng": ".dng"}[s.format]
        first = active[0]
        suffix = "_16bit" if high_precision else Path(s.profile).stem
        default = f"{first.path.stem}{suffix}{ext}"
        path = filedialog.asksaveasfilename(
            title="Develop and export",
            defaultextension=ext,
            initialdir=str(first.path.parent),
            initialfile=default,
            filetypes=(("TIFF image", "*.tif *.tiff"), ("Linear DNG", "*.dng"),
                       ("JPEG image", "*.jpg *.jpeg")),
        )
        if not path:
            return
        out = Path(path)
        if out.suffix.lower() not in (".jpg", ".jpeg", ".tif", ".tiff", ".dng"):
            out = out.with_suffix(ext)
        if out.exists() and not messagebox.askyesno("Overwrite", f"{out.name} already exists. Replace it?"):
            return
        profile = None
        if not (high_precision and s.format == "dng"):
            try:
                profile = self.catalog.get(s.profile)
            except Exception as exc:
                messagebox.showerror("Film profile", str(exc))
                return
        self._pending_inspect = None
        if self._preview_after:
            try:
                self.root.after_cancel(self._preview_after)
            except tk.TclError:
                pass
            self._preview_after = None
        if self._resize_after:
            try:
                self.root.after_cancel(self._resize_after)
            except tk.TclError:
                pass
            self._resize_after = None
        if self._preview_inflight and self._preview_job_id:
            self.manager.cancel(self._preview_job_id)
        job_id = uuid.uuid4().hex[:12]
        preview_out: Path | None = (
            None if (high_precision and s.format == "dng")
            else paths.cache_dir() / f"output-{job_id}.ppm")
        blend = "single" if s.mode == MODE_SINGLE else s.blend
        pmax_w, pmax_h = self._preview_bounds()
        selected = self.project.selected_exposure()
        reference = active.index(selected) if selected in active else len(active) // 2
        paths.jobs_dir().mkdir(parents=True, exist_ok=True)
        if high_precision:
            ref = active[reference]
            ex = ref.exif or {}
            args = self.bridge.develop16_args(
                [e.entry for e in active] if sln else [e.path for e in active],
                out, s.format, blend, s.weight,
                profile=profile.path if (profile and s.format == "tiff16") else None,
                push_pull=s.push_pull,
                exposure_seconds=ex.get("exposure_seconds"),
                fnumber=ex.get("fnumber"),
                iso=ex.get("iso"),
                captured_at=_exif_datetime(ex.get("captured_at", "")),
                source_name=ref.filename,
                lut=(s.lut or None) if s.format == "tiff16" else None,
                calibration=self._calibration_args(active),
                fusion=fusion,
                sln=self.project.container if sln else None,
                reference=reference,
                ram_budget_mb=s.ram_budget_mb,
                work_root=paths.jobs_dir(),
                preview_out=preview_out,
                preview_w=pmax_w,
                preview_h=pmax_h,
                seed=self.project.seed(),
                overrides=s.overrides(),
                film_engine=s.film_engine,
                look=("neutral" if s.format == "dng" else s.look),
                hdr_tonemap=s.hdr_tonemap,
                hdr_exposure=s.hdr_exposure,
                hdr_white=s.hdr_white,
                hdr_deghost=s.hdr_deghost,
                exposures=s.exposures if fusion == "hdr" else "",
            )
        else:
            args = self.bridge.develop_args(
                [e.entry for e in active] if sln else [e.path for e in active],
                out, s.format, s.quality, profile.path,
                blend, s.weight, self.project.seed(), preview_out, pmax_w, pmax_h,
                s.overrides(),
                fusion=fusion, sln=self.project.container if sln else None, sr_scale=s.sr_scale,
                reference=reference, ram_budget_mb=s.ram_budget_mb, work_root=paths.jobs_dir(),
                lut=s.lut or None, calibration=self._calibration_args(active),
                film_engine=s.film_engine, look=s.look,
                hdr_tonemap=s.hdr_tonemap, hdr_exposure=s.hdr_exposure,
                hdr_white=s.hdr_white, hdr_deghost=s.hdr_deghost,
                exposures=s.exposures if fusion == "hdr" else "",
            )
        cleanup = [Path(str(out) + ".part")]
        if preview_out is not None:
            cleanup.append(Path(str(preview_out) + ".part"))
        job = self.manager.submit(
            "develop", f"Developing {len(active)} exposure(s)", args, cleanup=cleanup,
        )
        self._job_meta[job.id] = {
            "kind": "develop", "output": str(out),
            "preview_out": "" if preview_out is None else str(preview_out),
            "format": s.format, "count": len(active), "fusion": fusion,
            "high_precision": high_precision,
        }
        self._set_busy(True)
        if high_precision:
            what = "HDR reconstruction" if fusion == "hdr" else "linear blend"
            film = ("scene-linear DNG (LUT and film bypassed)" if s.format == "dng"
                    else "16-bit sRGB with optional LUT and advanced film")
            self.status_var.set(
                f"Exporting {len(active)} exposure(s) at 16 bits ({what}; {film}) → {out}")
        else:
            self.status_var.set(f"Developing {len(active)} exposure(s) with {profile.name} → {out}")
        self.stage_var.set("develop")

    def export_sln(self, active: list[Exposure]) -> None:
        first = active[0]
        path = filedialog.asksaveasfilename(
            title="Export SLN container", defaultextension=".sln",
            initialdir=str(first.path.parent), initialfile=f"{first.path.stem}-x{len(active)}.sln",
            filetypes=(("SLN container", "*.sln"),),
        )
        if not path:
            return
        out = Path(path)
        if out.suffix.lower() != ".sln":
            out = out.with_suffix(".sln")
        if out.exists() and not messagebox.askyesno("Overwrite", f"{out.name} already exists. Replace it?"):
            return
        job = self.manager.submit(
            "sln-export", f"Exporting {len(active)} exposure(s) to {out.name}",
            self.bridge.sln_export_args([e.path for e in active], out),
            cleanup=[Path(str(out) + ".part")],
        )
        self._job_meta[job.id] = {"kind": "sln-export", "output": str(out), "count": len(active)}
        self._set_busy(True)
        self.status_var.set(f"Exporting {len(active)} exposure(s) to {out} (originals are copied byte-exact).")

    def _open_container(self, path: Path) -> None:
        """Replace the session with the container's entries, keeping the film settings."""
        if self.project.exposures:
            self._reset_project(settings=self.project.settings)
        self.import_paths([path])

    def cancel_job(self) -> None:
        if self.manager.cancel_current():
            self.status_var.set("Cancelling job — partial output will be removed…")
            self.stage_var.set("cancelling")
        else:
            self.status_var.set("No active job.")

    # --------------------------------------------------------------- jobs
    def _job_event(self, job: Job) -> None:
        self._events.put(job)

    def _drain_events(self) -> None:
        if self._closing:
            return
        try:
            while True:
                job = self._events.get_nowait()
                self._handle_job(job)
        except queue.Empty:
            pass
        self._drain_after = self.root.after(100, self._drain_events)

    def _handle_job(self, job: Job) -> None:
        if self.batch_runner.handle_event(job):
            batch_job = self.batch_runner.batch_for(job.id)
            cancelling = (job.status == "cancelled" and batch_job is not None
                          and batch_job.status == RUNNING)
            self.progress["value"] = max(0.0, min(1.0, job.progress)) * 100.0
            self.progress_label.configure(
                text=f"{job.progress * 100:0.0f}%  {job.stage or ''}".rstrip())
            self.stage_var.set(job.stage or "batch")
            if job.status == "done":
                self.status_var.set(
                    f"Batch job complete: {job.label} ({job.result.get('width', '?')}x"
                    f"{job.result.get('height', '?')})" if job.result else
                    f"Batch job complete: {job.label}")
                self.progress["value"] = 100.0
                self.progress_label.configure(text="done")
            elif job.status == "failed":
                self.status_var.set(f"Batch job failed: {job.label} — press Details in the queue.")
            elif job.status == "cancelled" and not cancelling:
                self.status_var.set(f"Batch job cancelled: {job.label}.")
            elif cancelling:
                self.status_var.set(f"Cancelling {job.label} — removing partial output…")
            self._set_busy(self.manager.busy())
            if not self.manager.busy():
                self.stage_var.set("idle")
                self._update_info()
            return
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
                if self._pending_inspect is not None and self.project.ready:
                    inspect = self._pending_inspect
                    self._pending_inspect = None
                    self.root.after(50, lambda: self._request_preview(inspect))
            elif job.status == "failed" and e is not None:
                e.status = "error"
                e.error = job.error
                self._pending_inspect = None
                self._refresh_tree(self.project.selected)
                hint = getattr(job, "error_hint", "")
                self.status_var.set(f"Cache failed for {e.filename}: {job.error}"
                                    + (f" — {hint}" if hint else ""))
            elif job.status == "cancelled" and e is not None:
                e.status = "pending"
        elif kind == "preview":
            current = job.id == self._preview_job_id
            if current:
                self._preview_inflight = False
                self._preview_job_id = None
                self._preview_current_key = ""
            if job.status == "done" and current:
                self._show_preview_file(meta.get("preview_out", ""), meta.get("before_out"))
                r = job.result or {}
                if meta.get("inspect"):
                    text = (f"Inspection ready ({r.get('width')}x{r.get('height')}, "
                            f"single exposure).")
                else:
                    text = (f"Preview ready ({r.get('width')}x{r.get('height')}, "
                            f"{r.get('frames')} frame(s)).")
                if r.get("registered"):
                    moving = sum(int(x.get("moving_tiles") or 0)
                                 for x in r.get("registration") or [])
                    text = (f"Registered preview ({r.get('frames_used')}/{r.get('frames')} frames"
                            + (", cached transforms" if r.get("cached") else ", transforms cached")
                            + (f", {moving} motion tile(s) masked" if moving else "")
                            + f"; {r.get('width')}x{r.get('height')}).")
                self.status_var.set(text)
            elif job.status == "failed" and current:
                if self._pending_inspect is None:
                    hint = getattr(job, "error_hint", "")
                    self.status_var.set(f"Preview failed: {job.error}")
                    messagebox.showerror("Preview", job.error + (f"\n\n{hint}" if hint else ""))
            elif job.status == "cancelled" and current:
                if self._pending_inspect is None:
                    self.status_var.set("Preview cancelled.")
            if self._pending_inspect is not None:
                inspect = self._pending_inspect
                self._pending_inspect = None
                self.root.after(0, lambda: self._request_preview(inspect))
        elif kind == "develop":
            if job.status == "done":
                out = meta.get("output", "")
                self.last_output = out
                self.output_var.set(f"Last export: {Path(out).name}")
                preview = meta.get("preview_out", "")
                if preview:
                    self._show_preview_file(preview, resizable=False)
                r = job.result or {}
                text = (f"Exported {out} ({r.get('width')}x{r.get('height')}, "
                        f"{r.get('frames')} frame(s), {str(r.get('format', '')).upper()}")
                if r.get("fusion") in ("denoise", "superres", "hdr"):
                    excluded = [f"#{x['source'] + 1}: {x['reason']}" for x in r.get("registration", [])
                                if not x.get("used") and x.get("reason")]
                    text += f", {r['fusion']}"
                    if r.get("frames_used", 0) >= 0:
                        text += f", {r['frames_used']} registered"
                        if excluded:
                            text += f", excluded {', '.join(excluded)}"
                    if r.get("bands_resumed"):
                        text += f", {r['bands_resumed']} band(s) resumed"
                    if r["fusion"] == "hdr":
                        hdr = r.get("hdr") or {}
                        if hdr.get("tonemap"):
                            text += f", {hdr['tonemap']} tone map"
                        if r.get("format") == "dng" and hdr.get("dng_baseline_ev") is not None:
                            text += f", BaselineExposure {hdr['dng_baseline_ev']:+.2f} EV"
                sr = r.get("sr_backend") or {}
                if r.get("fusion") == "superres" and sr:
                    if sr.get("used") == "vulkan":
                        text += f", Vulkan ({sr.get('device') or 'GPU'})"
                    elif sr.get("used") == "cpu":
                        text += ", CPU"
                        if sr.get("requested") in ("auto", "vulkan") and sr.get("fallback_reason"):
                            text += f" (GPU fallback: {sr['fallback_reason']})"
                if r.get("bits") == 16:
                    rss = int((r.get("memory") or {}).get("peak_rss", 0))
                    text += f", 16-bit {r.get('encoding', '')} data"
                    if rss:
                        text += f", {rss / (1 << 20):.1f} MiB peak RSS"
                self.status_var.set(text + ").")
                self.stage_var.set("exported")
            elif job.status == "failed":
                self.status_var.set(f"Develop failed: {job.error}")
                hint = getattr(job, "error_hint", "")
                messagebox.showerror("Develop & Export",
                                     job.error + (f"\n\n{hint}" if hint else ""))
            elif job.status == "cancelled":
                resumable = meta.get("fusion") in ("denoise", "superres")
                self.status_var.set("Develop cancelled — no output was written."
                                    + (" Finished bands are kept; exporting again resumes." if resumable else ""))
                self.stage_var.set("cancelled")
        elif kind in ("sln-export", "sln-recover"):
            out = Path(meta.get("output", ""))
            if job.status == "done":
                r = job.result or {}
                self.status_var.set(f"Wrote {out} ({r.get('count')} exposure(s), verified).")
                if kind == "sln-recover" or messagebox.askyesno(
                    "SLN container exported",
                    f"{out.name} holds {r.get('count')} verified exposure(s).\n\n"
                    "Open it now for desktop development (registration, denoise, super-resolution)?",
                ):
                    self._open_container(out)
            elif job.status == "failed":
                self.status_var.set(f"{kind} failed: {job.error}")
                messagebox.showerror("SLN container", job.error)
            elif job.status == "cancelled":
                self.status_var.set("Cancelled — no container was written.")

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
            iid = e.key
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
                    target = e.key
                    break
            if target and target in self.tree.get_children(""):
                self.tree.selection_set(target)
                self.tree.see(target)

    def close(self) -> None:
        self._closing = True
        for attr in ("_drain_after", "_cache_after", "_sashes_after", "_notice_after",
                     "_save_after", "_preview_after", "_resize_after"):
            after_id = getattr(self, attr, None)
            if after_id:
                try:
                    self.root.after_cancel(after_id)
                except tk.TclError:
                    pass
                setattr(self, attr, None)
        try:
            self._save_settings()
        except Exception:
            pass
        try:
            self._close_library()
        except Exception:
            pass
        try:
            self.batch_runner.begin_close()
        except Exception:
            pass
        self.manager.shutdown(timeout=5.0)
        try:
            self.batch_runner.close()
        except Exception:
            pass
        if self._save_after:
            try:
                self.root.after_cancel(self._save_after)
            except tk.TclError:
                pass
            self._save_after = None
        self.root.destroy()

