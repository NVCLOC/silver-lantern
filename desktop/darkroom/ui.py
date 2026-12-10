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
from . import develop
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
from .ui_export import ExportJobsMixin
from .ui_library import LibraryMixin, LibraryPanel
from .ui_preview import PreviewMixin
from .ui_panels import build_advanced_tab, build_right_panel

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


class DarkroomApp(LibraryMixin, PreviewMixin, ExportJobsMixin):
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
        build_right_panel(self, parent, FILM_SLIDERS)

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
        build_advanced_tab(self, parent, ADVANCED_SLIDERS)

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

    def _save_project(self) -> None:
        try:
            self.project.save()
        except OSError as exc:
            messagebox.showerror("Session", f"Could not save the session file: {exc}")

    def _reset_project(self, settings: FilmSettings | None = None) -> None:
        self._cancel_preview_work()
        self._preview_before_photo = None
        self._preview_after_photo = None
        self._preview_has_before = False
        self.project = new_project(self.catalog.first())
        if settings is not None:
            self.project.settings = settings
        self.project.sidecar = paths.sessions_dir() / "session.json"
        self._save_project()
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
        self._save_project()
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
        if out.suffix.lower() != ".sln":
            out = out.with_suffix(".sln")
        if str(out.resolve()).casefold() == str(exc.path.resolve()).casefold():
            messagebox.showerror("Incomplete SLN container",
                                 "The recovered container cannot replace the damaged file. "
                                 "Choose a different name.")
            return
        job = self.manager.submit("sln-recover", f"Recovering {exc.path.name}",
                                  self.bridge.sln_recover_args(exc.path, out),
                                  cleanup=[Path(str(out) + ".part")])
        self._job_meta[job.id] = {"kind": "sln-recover", "output": str(out)}
        self._set_busy(True)

    def toggle_reject(self) -> None:
        e = self.project.toggle_reject()
        if e is None:
            return
        self._save_project()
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
        try:
            return self._calibration_args_strict(exposures)
        except calibration_mod.CalibrationError as exc:
            self.status_var.set(f"Sensor calibration not applied: {exc}")
            return []

    def _calibration_args_strict(self, exposures: list[Exposure]) -> list[str]:
        """Calibration options; raises CalibrationError when the selected profile fails."""
        path = self.project.settings.calibration
        if not path:
            return []
        cached = getattr(self, "_cal_profile", None)
        try:
            stamp = Path(path).stat()
            key = (path, stamp.st_mtime_ns, stamp.st_size)
        except OSError:
            key = (path, None, None)
        if not cached or cached[0] != key:
            cached = (key, calibration_mod.load(path))
            self._cal_profile = cached
        return calibration_mod.bridge_args(cached[1], [(e.exif or {}).get("iso") for e in exposures])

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
            fresh = thumb.is_file() and thumb.stat().st_mtime >= cache.stat().st_mtime
        except OSError:
            return
        if fresh:
            self._load_thumb(e, thumb)
            return
        # the bridge runs on the job thread; _handle_job loads the result
        job = self.manager.submit("thumb", f"Thumbnail {e.filename}",
                                  self.bridge.thumb_args(cache, thumb, 84, 56))
        self._job_meta[job.id] = {"kind": "thumb", "fingerprint": e.fingerprint,
                                  "thumb": str(thumb)}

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

